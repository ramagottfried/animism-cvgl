#include "cv/processors/ProcessorBasic.hpp"
#include "cvglTheadPool.hpp"

using namespace cv;
using namespace std;

ProcessorBasic::ProcessorBasic() {
    // Initialize kernels
    int er = m_erosion_size.load();
    int di = m_dilation_size.load();

    // No need to lock in constructor (single thread)
    m_er_element = getStructuringElement(MORPH_RECT, 
        Size(2 * er + 1, 2 * er + 1), Point(er, er));
        
    m_di_element = getStructuringElement(MORPH_RECT, 
        Size(2 * di + 1, 2 * di + 1), Point(di, di));
}

// Helper to update kernels thread-safely with optimization
void ProcessorBasic::setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size) {
    if (new_size < 0) new_size = 0;
    if (new_size > 20) new_size = 20;

    // Check if changed
    if (target_size_atomic.load() == new_size) return;

    // Update
    target_size_atomic = new_size;
    
    // Lock and regenerate kernel
    std::lock_guard<std::mutex> lock(m_mutex);
    target_mat = getStructuringElement(MORPH_RECT, 
        Size(2 * new_size + 1, 2 * new_size + 1), Point(new_size, new_size));
}



void ProcessorBasic::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    // 1. Cache the input 
    input.copyTo(m_src_color_sized);
    
    // 2. Convert to Gray
    cv::UMat src_gray;
    cvtColor(m_src_color_sized, src_gray, COLOR_RGB2GRAY);

    // Color Space Conversion for Stats (Legacy behavior)
    int cm = m_color_mode.load();
    switch (cm) {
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
    int er_sz = m_erosion_size.load();
    int di_sz = m_dilation_size.load();
    
    {
        // Lock for morphology kernel usage
        std::lock_guard<std::mutex> lock(m_mutex);
        if (er_sz > 0) erode(src_blur_gray, src_blur_gray, m_er_element);
        if (di_sz > 0) dilate(src_blur_gray, src_blur_gray, m_di_element);
    }
    
    // 6. Threshold
    threshold(src_blur_gray, m_threshold_output, m_thresh.load(), 255, THRESH_BINARY);
    
    // Output
    output = m_threshold_output;
    setMask(output);
}

void ProcessorBasic::getPixStats(AnalysisData& data) {
    if (m_src_color_sized.empty()) return;

    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    // Split color image
    std::vector<cv::UMat> channels;
    cv::split(m_src_color_sized, channels);
    
    int cm = m_color_mode.load();
    
    // Assign names based on color mode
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
    
    // Add Sobel
    layers.push_back(m_sob);
    names.push_back("sobel");
    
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
    
    // Optimization: MOVE data instead of cloning to save bandwidth.
    // This empties the member variables, causing re-allocation next frame,
    // but avoids the expensive deep copy (clone).
    cv::UMat threshold_clone = std::move(m_threshold_output);
    cv::UMat color_src = std::move(m_src_color_sized);
    cv::UMat sob = std::move(m_sob);
    
    int mode = m_color_mode.load(); // atomic int copy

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
            
            // Add Sobel
            layers.push_back(sob);
            names.push_back("sobel");
            
            measureStats(data, layers, names);
        }
        
        if (onComplete) onComplete(data);
    });
}
