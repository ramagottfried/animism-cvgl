#include "cv/processors/ProcessorDifference.hpp"
#include <opencv2/imgproc.hpp>
#include "cvglTheadPool.hpp"

using namespace cv;
using namespace std;

ProcessorDifference::ProcessorDifference() {
    int er = m_erosion_size.load();
    int di = m_dilation_size.load();

    m_er_element = getStructuringElement(MORPH_RECT, 
        Size(2 * er + 1, 2 * er + 1), Point(er, er));
        
    m_di_element = getStructuringElement(MORPH_RECT, 
        Size(2 * di + 1, 2 * di + 1), Point(di, di));
}

void ProcessorDifference::reset() {
    m_prev_frame.release();
}

void ProcessorDifference::setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size) {
    if (new_size < 0) new_size = 0;
    if (new_size > 20) new_size = 20;

    if (target_size_atomic.load() == new_size) return;

    target_size_atomic = new_size;
    
    std::lock_guard<std::mutex> lock(m_mutex);
    target_mat = getStructuringElement(MORPH_RECT, 
        Size(2 * new_size + 1, 2 * new_size + 1), Point(new_size, new_size));
}





void ProcessorDifference::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    input.copyTo(m_resized);
    
    if (m_prev_frame.empty()) {
        m_prev_frame = m_resized.clone();
        // Return blank or current? User wants diff, so first frame has no diff.
        output = UMat::zeros(m_resized.size(), CV_8UC1);
        m_threshold_output = output; 
        return;
    }
    
    // Legacy Logic: subtract(prev, current)
    // Note: this is directional/signed (clamped to 0).
    // Use member m_diff
    absdiff(m_resized, m_prev_frame, m_diff);
    
    // Update prev frame with CURRENT frame (for next iteration)
    m_prev_frame = m_resized.clone();
    
    // Convert diff to local gray for processing
    cv::UMat gray;
    cvtColor(m_diff, gray, COLOR_RGB2GRAY);
    
    // Invert?
    if (m_invert.load()) {
        bitwise_not(gray, gray);
    }
    
    // Color Space Conversion for Stats (on m_resized)
    int cm = m_color_mode.load();
    switch (cm) {
    case 1:
        cvtColor(m_resized, m_resized, COLOR_BGR2HLS_FULL);
        break;
    case 2:
        cvtColor(m_resized, m_resized, COLOR_BGR2Lab);
        break;
    default:
        break;
    }
    
    // Blur
    int k = m_gauss_ksize.load();
    if (k % 2 == 0) k++; 
    GaussianBlur(gray, gray, Size(k, k), m_gauss_sigma.load(), m_gauss_sigma.load());

    // Morphology
    int er_sz = m_erosion_size.load();
    int di_sz = m_dilation_size.load();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (er_sz > 0) erode(gray, gray, m_er_element);
        if (di_sz > 0) dilate(gray, gray, m_di_element);
    }
    
    // Threshold
    threshold(gray, m_threshold_output, m_thresh.load(), 255, THRESH_BINARY);
    
    // Sobel
    Sobel(gray, m_sob, CV_32F, 1, 1);

    output = m_threshold_output;

    // m_threshold_output is also returned for mask
    setMask(output);
}

void ProcessorDifference::getPixStats(AnalysisData& data) {
    if (m_resized.empty()) return;

    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    // Split color image
    std::vector<cv::UMat> channels;
    cv::split(m_resized, channels);
    
    // Assign names based on color mode
    int cm = m_color_mode.load();
    if (cm == 0) { // BGR
        names = {"b", "g", "r"};
    } else if (cm == 1) { // HLS
        names = {"h", "l", "s"};
    } else { // Lab (default)
        // Lab channel order in OpenCV is L, a, b
        names = {"l", "a", "b"};
    }
    
    // Add color channels
    for(size_t i=0; i<channels.size(); ++i) {
        layers.push_back(channels[i]);
    }
    
    if (!m_sob.empty()) {
        layers.push_back(m_sob);
        names.push_back("sobel");
    }
    
    measureStats(data, layers, names);
}

void ProcessorDifference::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
    // Clone for thread safety (Reverted std::move due to potential hang issues with m_prev_frame interaction?)
    cv::UMat threshold_clone = m_threshold_output.clone();
    cv::UMat color_src = m_resized.clone();
    cv::UMat sob = m_sob.clone();
    int mode = m_color_mode.load();
    
    m_main_pool->enqueue([this, threshold_clone, color_src, sob, mode, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        if (!color_src.empty()) {
            std::vector<cv::UMat> layers;
            std::vector<std::string> names;
            
            std::vector<cv::UMat> channels;
            cv::split(color_src, channels);
            
            if (mode == 0)      names = {"b", "g", "r"};
            else if (mode == 1) names = {"h", "l", "s"};
            else                names = {"l", "a", "b"};
            
            for(const auto& c : channels) layers.push_back(c);
            
            if (!sob.empty()) {
                layers.push_back(sob);
                names.push_back("sobel");
            }
            
            measureStats(data, layers, names);
        }
        
        if (onComplete) onComplete(data);
    });
}
