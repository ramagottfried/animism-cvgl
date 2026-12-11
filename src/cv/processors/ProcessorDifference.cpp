#include "cv/processors/ProcessorDifference.hpp"
#include <opencv2/imgproc.hpp>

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

    std::lock_guard<std::mutex> lock(m_mutex);
    if (target_size_atomic.load() == new_size) return;
    target_size_atomic = new_size;
    target_mat = getStructuringElement(MORPH_RECT, 
        Size(2 * new_size + 1, 2 * new_size + 1), Point(new_size, new_size));
}





void ProcessorDifference::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    input.copyTo(m_resized);
    
    if (m_prev_frame.empty() || m_prev_frame.size() != m_resized.size()) {
        m_prev_frame = m_resized.clone();
        // First frame has no diff.
        output = UMat::zeros(m_resized.size(), CV_8UC1);
        m_threshold_output = output; 
        return;
    }
    
    absdiff(m_resized, m_prev_frame, m_diff);
    
    // Update prev frame with CURRENT frame (for next iteration)
    m_prev_frame = m_resized.clone();
    
    // Convert diff to local gray for processing
    cv::UMat gray;
    cvtColor(m_diff, gray, COLOR_BGR2GRAY);
    
    if (m_invert.load()) {
        bitwise_not(gray, gray);
    }
    
    // Color Space Conversion and Sobel moved to the analysis worker (colorLayers)
    
    // Blur
    int k = m_gauss_ksize.load();
    if (k % 2 == 0) k++; 
    GaussianBlur(gray, gray, Size(k, k), m_gauss_sigma.load(), m_gauss_sigma.load());

    // Morphology
    int er_sz = m_erosion_size.load();
    int di_sz = m_dilation_size.load();
    
    cv::Mat local_er, local_di;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (er_sz > 0) local_er = m_er_element;
        if (di_sz > 0) local_di = m_di_element;
    }
    
    // Applied outside the lock so a kernel update from the GUI/OSC thread is not blocked.
    if (er_sz > 0) erode(gray, gray, local_er);
    if (di_sz > 0) dilate(gray, gray, local_di);
    
    // Threshold
    threshold(gray, m_threshold_output, m_thresh.load(), 255, THRESH_BINARY);

    output = m_threshold_output;

    publish("display", output);
}

ICVProcessor::AnalysisInput ProcessorDifference::analysisInput()
{
    if (m_threshold_output.empty()) return {};
    return {std::move(m_threshold_output),
            [src = std::move(m_resized), mode = m_color_mode.load()]
            { return colorLayers(src, mode); }};
}
