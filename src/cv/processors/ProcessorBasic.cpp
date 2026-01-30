#include "cv/processors/ProcessorBasic.hpp"
#include <iostream>
#include "cvglTheadPool.hpp"

using namespace cv;
using namespace std;

ProcessorBasic::ProcessorBasic() {
    // Initialize kernels
    updateKernels();
}

void ProcessorBasic::updateKernels() {
    m_er_element = getStructuringElement(MORPH_RECT, 
        Size(2 * m_erosion_size + 1, 2 * m_erosion_size + 1), Point(m_erosion_size, m_erosion_size));
        
    m_di_element = getStructuringElement(MORPH_RECT, 
        Size(2 * m_dilation_size + 1, 2 * m_dilation_size + 1), Point(m_dilation_size, m_dilation_size));
}

void ProcessorBasic::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    // 1. Cache the input as the color source (it is already resized by preprocess)
    // Note: input is const, but m_src_color_sized is a member used for stats later.
    // If input is not RGB/BGR (it usually is), we might need conversion?
    // preprocess passes resized frame from video capture, which is typically RGB/BGR.
    input.copyTo(m_src_color_sized);
    
    // 2. Convert to Gray (via intermediary color space if desired)
    // Original code did RGB->Gray. Then RGB->Lab/HLS (unused?) then used Gray?
    // Let's stick to the effective logic: RGB -> Gray.
    // Actually, original code converted src_color_sized to Gray.
    // AND converted src_color_sized to HLS/Lab.
    // But then mostly operated on src_gray.
    cv::UMat src_gray;
    cvtColor(m_src_color_sized, src_gray, COLOR_RGB2GRAY);

    // Color Space Conversion for Stats (Legacy behavior)
    switch (m_color_mode) {
    case 1:
        cvtColor(m_src_color_sized, m_src_color_sized, COLOR_BGR2HLS_FULL);
        break;
    case 2:
        cvtColor(m_src_color_sized, m_src_color_sized, COLOR_BGR2Lab);
        break;
    default:
        break;
    }

    if (m_invert.load()) {
        bitwise_not(src_gray, src_gray);
    }
    
    // 3. Sobel (for focus measurement)
    Sobel(src_gray, m_sob, CV_32F, 1, 1);

    // 4. Blur
    cv::UMat src_blur_gray;
    int k = m_gauss_ksize.load();
    if (k % 2 == 0) k++; // Ensure odd
    GaussianBlur(src_gray, src_blur_gray, Size(k, k), m_gauss_sigma.load(), m_gauss_sigma.load());
    
    // 5. Morphology
    if (m_erosion_size > 0) erode(src_blur_gray, src_blur_gray, m_er_element);
    if (m_dilation_size > 0) dilate(src_blur_gray, src_blur_gray, m_di_element);
    
    // 6. Threshold
    threshold(src_blur_gray, m_threshold_output, m_thresh.load(), 255, THRESH_BINARY);
    
    // Output
    output = m_threshold_output;
}

void ProcessorBasic::getPixStats(AnalysisData& data) {
    if (m_src_color_sized.empty()) return;

    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    // Split color image
    std::vector<cv::UMat> channels;
    cv::split(m_src_color_sized, channels);
    
    // Assign names based on color mode
    if (m_color_mode == 0) { // BGR
        names = {"b", "g", "r"};
    } else if (m_color_mode == 1) { // HLS
        names = {"h", "l", "s"};
    } else { // Lab (default)
        // Lab channel order in OpenCV is L, a, b
        names = {"l", "a", "b"};
    }
    
    // Add color channels
    for(size_t i=0; i<channels.size(); ++i) {
        layers.push_back(channels[i]);
    }
    
    // Add Sobel if exists
    if (!m_sob.empty()) {
        layers.push_back(m_sob);
        names.push_back("sobel");
    }
    
    measureStats(data, layers, names);
}

void ProcessorBasic::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
    // Clone data for thread safety
    cv::UMat threshold_clone = m_threshold_output.clone();
    cv::UMat color_src = m_src_color_sized.clone();
    cv::UMat sob = m_sob.clone();
    int mode = m_color_mode; // atomic int copy

    // Enqueue to thread pool
    m_main_pool->enqueue([this, threshold_clone, color_src, sob, mode, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        // 1. Geometry Analysis
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        // 2. Pixel Stats (Thread-safe logic duplicated from getPixStats)
        if (!color_src.empty()) {
            std::vector<cv::UMat> layers;
            std::vector<std::string> names;
            
            // Split color image
            std::vector<cv::UMat> channels;
            cv::split(color_src, channels);
            
            // Assign names
            if (mode == 0)      names = {"b", "g", "r"};
            else if (mode == 1) names = {"h", "l", "s"};
            else                names = {"l", "a", "b"};
            
            // Add Sobel if available
            for(auto& c : channels) layers.push_back(c);
            
            if(!sob.empty()) {
                layers.push_back(sob);
                names.push_back("sobel");
            }
            
            measureStats(data, layers, names);
        }
        
        if (onComplete) onComplete(data);
    });
}
