#include "cv/processors/ProcessorCanny.hpp"
#include "cvglTheadPool.hpp"

using namespace cv;
using namespace std;

ProcessorCanny::ProcessorCanny() {}

void ProcessorCanny::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    input.copyTo(m_resized);
    
    // Legacy Canny Logic:
    // 1. Convert to Gray
    cv::UMat src_gray;
    cvtColor(m_resized, src_gray, COLOR_RGB2GRAY);
    
    // 2. Invert?
    if (m_invert.load()) {
        bitwise_not(src_gray, src_gray);
    }
    
    // 3. Canny (m_edge_output is cached for mask display)
    Canny(src_gray, m_edge_output, m_min_thresh.load(), m_max_thresh.load());
    setMask(m_edge_output);
    
    // 4. Post-Canny processing (Thick edges)
    // Legacy used m_gauss_ksize, defaults 5/25
    cv::UMat src_blur_gray;
    int k = m_gauss_ksize.load();
    if (k % 2 == 0) k++; 
    GaussianBlur(m_edge_output, src_blur_gray, Size(k, k), m_gauss_sigma.load(), m_gauss_sigma.load());
    
    // kernels?
    // Using default (empty) kernels for simple erosion/dilation as per legacy if members not set
    // But legacy used m_er_element which was updated by Erosion parameter.
    // I haven't added erosion param to Canny. Assuming 0 for now (no-op).
    
    // 5. Threshold
    threshold(src_blur_gray, m_threshold_output, m_thresh.load(), 255, THRESH_BINARY);
    
    output = m_threshold_output;
}

void ProcessorCanny::getPixStats(AnalysisData& data) {
    if (m_resized.empty()) return;

    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    // RGB Channels
    std::vector<cv::UMat> channels;
    cv::split(m_resized, channels);
    
    // Assuming RGB input
    names = {"r", "g", "b"};
    for(auto& c : channels) {
        layers.push_back(c);
    }
    
    // Edge layer (intensity)
    if (!m_edge_output.empty()) {
        layers.push_back(m_edge_output);
        names.push_back("edge");
    }
    
    measureStats(data, layers, names);
}

void ProcessorCanny::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
    // Optimization: MOVE data instead of cloning.
    // Canny is stateless per frame, so moving these is safe.
    cv::UMat threshold_clone = std::move(m_threshold_output);
    cv::UMat color_src = std::move(m_resized);
    cv::UMat edge = std::move(m_edge_output);
    
    m_main_pool->enqueue([this, threshold_clone, color_src, edge, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        if (!color_src.empty()) {
            std::vector<cv::UMat> layers;
            std::vector<std::string> names;
            
            std::vector<cv::UMat> channels;
            cv::split(color_src, channels);
            
            names = {"r", "g", "b"};
            for(const auto& c : channels) layers.push_back(c);
            
            if (!edge.empty()) {
                layers.push_back(edge);
                names.push_back("edge");
            }
            
            measureStats(data, layers, names);
        }
        
        if (onComplete) onComplete(data);
    });
}
