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



    // Color conversion and Sobel moved to analyzeAsync for performance
    
    if (m_invert.load()) {
        bitwise_not(src_gray, src_gray);
    }

    // 4. Blur
    cv::UMat src_blur_gray;
    int k = m_gauss_ksize.load();
    if (k % 2 == 0) k++; // Ensure odd
    GaussianBlur(src_gray, src_blur_gray, Size(k, k), m_gauss_sigma.load(), m_gauss_sigma.load());
    
    // 5. Morphology
    int er_sz = m_erosion_size.load();
    int di_sz = m_dilation_size.load();
    
    cv::Mat local_er, local_di;

    {
        // Lock for morphology kernel usage
        std::lock_guard<std::mutex> lock(m_mutex);
        if (er_sz > 0) local_er = m_er_element;
        if (di_sz > 0) local_di = m_di_element;
    }
    
    // Perform operations OUTSIDE the lock to decrease contention
    if (er_sz > 0) erode(src_blur_gray, src_blur_gray, local_er);
    if (di_sz > 0) dilate(src_blur_gray, src_blur_gray, local_di);
    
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
    
    // Use shared feature computation
    // Note: m_src_color_sized is modified in place for color conversion, which mimics original behavior
    // but we might want to be careful if multiple calls happen? 
    // Original code: if (cm) cvtColor(m_src_color_sized, m_src_color_sized, ...);
    // So yes, it modifies the member variable.
    
    // However, computeFeatureLayers takes UMat& color_src.
    // If we pass m_src_color_sized directly, it will be modified.
    // Is this safe? getPixStats is called mainly for debugging/snapshots.
    // The original code DID modify m_src_color_sized in process() anyway (until I moved it).
    // Wait, I moved it to analyzeAsync.
    // If I call it here, I should probably work on a clone if I don't want to mess up the next frame?
    // Actually, getPixStats is synchronous.
    
    // Let's pass a clone to avoid side effects on the member variable state
    cv::UMat color_clone = m_src_color_sized.clone();
    computeFeatureLayers(color_clone, m_color_mode.load(), layers, names);
    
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
    cv::UMat threshold_clone = std::move(m_threshold_output);
    cv::UMat color_src = std::move(m_src_color_sized);
    
    int mode = m_color_mode.load(); // atomic int copy

    // Enqueue to thread pool
    m_main_pool->enqueue([this, threshold_clone, color_src, mode, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        // 1. Geometry Analysis
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        // 2. Pixel Stats
        if (!color_src.empty()) {
            std::vector<cv::UMat> layers;
            std::vector<std::string> names;
            
            computeFeatureLayers(color_src, mode, layers, names);
            measureStats(data, layers, names);
        }
        
        if (onComplete) onComplete(data);
    });
}
