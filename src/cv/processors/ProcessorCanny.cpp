#include "cv/processors/ProcessorCanny.hpp"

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
    
    // 3. Canny
    Canny(src_gray, m_edge_output, m_min_thresh.load(), m_max_thresh.load());
    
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

