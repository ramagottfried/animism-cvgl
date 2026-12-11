#include "cv/processors/ProcessorBasic.hpp"

using namespace cv;
using namespace std;

ProcessorBasic::ProcessorBasic() {
    int er = m_erosion_size.load();
    int di = m_dilation_size.load();

    m_er_element = getStructuringElement(MORPH_RECT, 
        Size(2 * er + 1, 2 * er + 1), Point(er, er));
        
    m_di_element = getStructuringElement(MORPH_RECT, 
        Size(2 * di + 1, 2 * di + 1), Point(di, di));
}

void ProcessorBasic::setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size) {
    if (new_size < 0) new_size = 0;
    if (new_size > 20) new_size = 20;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (target_size_atomic.load() == new_size) return;
    target_size_atomic = new_size;
    target_mat = getStructuringElement(MORPH_RECT, 
        Size(2 * new_size + 1, 2 * new_size + 1), Point(new_size, new_size));
}



void ProcessorBasic::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    // 1. Cache the input 
    input.copyTo(m_src_color_sized);
    
    // 2. Convert to Gray
    cv::UMat src_gray;
    cvtColor(m_src_color_sized, src_gray, COLOR_BGR2GRAY);



    // Color conversion and Sobel moved to the analysis worker (colorLayers) for performance
    
    if (m_invert.load()) {
        bitwise_not(src_gray, src_gray);
    }

    // 4. Blur
    cv::UMat src_blur_gray;
    int k = m_gauss_ksize.load();
    if (k % 2 == 0) k++; // kernel size must be odd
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
    
    // Applied outside the lock to decrease contention.
    if (er_sz > 0) erode(src_blur_gray, src_blur_gray, local_er);
    if (di_sz > 0) dilate(src_blur_gray, src_blur_gray, local_di);
    
    // 6. Threshold
    threshold(src_blur_gray, m_threshold_output, m_thresh.load(), 255, THRESH_BINARY);
    
    output = m_threshold_output;
    publish("display", output);
}

ICVProcessor::AnalysisInput ProcessorBasic::analysisInput()
{
    if (m_threshold_output.empty()) return {};
    return {std::move(m_threshold_output),
            [src = std::move(m_src_color_sized), mode = m_color_mode.load()]
            { return colorLayers(src, mode); }};
}
