#include "cv/processors/ProcessorCanny.hpp"
#include "utils/ThreadPool.hpp"

using namespace cv;
using namespace std;

ProcessorCanny::ProcessorCanny() {}

void ProcessorCanny::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    input.copyTo(m_resized);
    
    // 1. Convert to Gray
    cv::UMat src_gray;
    cvtColor(m_resized, src_gray, COLOR_BGR2GRAY);
    
    if (m_invert.load()) {
        bitwise_not(src_gray, src_gray);
    }
    
    // 3. Canny (m_edge_output is cached for mask display)
    Canny(src_gray, m_edge_output, m_min_thresh.load(), m_max_thresh.load());

    // Mask edges if requested
    int mask_h = m_edge_mask_h.load();
    int mask_v = m_edge_mask_v.load();
    
    if ((mask_h > 0 || mask_v > 0) && !m_edge_output.empty()) {
        int w = m_edge_output.cols;
        int h = m_edge_output.rows;
        if (mask_v > 0) {
            cv::rectangle(m_edge_output, cv::Rect(0, 0, w, mask_v), cv::Scalar(0), -1);
            cv::rectangle(m_edge_output, cv::Rect(0, h - mask_v, w, mask_v), cv::Scalar(0), -1);
        }
        if (mask_h > 0) {
            cv::rectangle(m_edge_output, cv::Rect(0, 0, mask_h, h), cv::Scalar(0), -1);
            cv::rectangle(m_edge_output, cv::Rect(w - mask_h, 0, mask_h, h), cv::Scalar(0), -1);
        }
    }

    publish("display", m_edge_output);
    
    // 4. Post-Canny processing (thick edges)
    cv::UMat src_blur_gray;
    int k = m_gauss_ksize.load();
    if (k % 2 == 0) k++; 
    GaussianBlur(m_edge_output, src_blur_gray, Size(k, k), m_gauss_sigma.load(), m_gauss_sigma.load());
    
    // 5. Threshold
    threshold(src_blur_gray, m_threshold_output, m_thresh.load(), 255, THRESH_BINARY);
    
    output = m_threshold_output;
}

ICVProcessor::AnalysisInput ProcessorCanny::analysisInput()
{
    if (m_threshold_output.empty()) return {};

    cv::UMat color_src = std::move(m_resized);
    cv::UMat edge = std::move(m_edge_output);

    return {std::move(m_threshold_output), [this, color_src, edge](AnalysisData &data) mutable {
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
    }};
}

