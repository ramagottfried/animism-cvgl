#include "cv/processors/ProcessorGraphSeg.hpp"
#include "cvglTheadPool.hpp"
#include <opencv2/photo.hpp>
#include <iostream>

using namespace cv;
using namespace std;

ProcessorGraphSeg::ProcessorGraphSeg() {
    m_segmenter = cv::ximgproc::segmentation::createGraphSegmentation();
}

std::vector<Parameter> ProcessorGraphSeg::getParameters() {
    std::vector<Parameter> params;
    
    params.push_back({
        "/analysis/color_mode", 
        "Set color space (0=BGR, 1=HLS, 2=Lab)", 
        [this](const auto& v) { m_color_mode = v.getInt(); },
        ::ParamType::INT,
        nullptr,
        [this]() { return m_color_mode.load(); },
        0.0f, 2.0f
    });
    
    params.push_back({
        "/seg/scale", "Segmentation scale parameter.", 
        [this](const auto& v) { m_seg_scale = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_seg_scale.load(); }, nullptr, 10.0f, 1000.0f
    });

    params.push_back({
        "/seg/sigma", "Segmentation Gaussian sigma.", 
        [this](const auto& v) { m_seg_sigma = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_seg_sigma.load(); }, nullptr, 0.1f, 5.0f
    });
    
    params.push_back({
        "/seg/min_size", "Segmentation minimum component size.", 
        [this](const auto& v) { m_seg_min_size = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_seg_min_size.load(); }, nullptr, 1.0f, 1000.0f
    });
    
    params.push_back({
        "/seg/process_res", "Internal resolution for processing (lower = faster).", 
        [this](const auto& v) { m_process_res = v.getInt(); },
        ::ParamType::INT, nullptr, [this]() { return m_process_res.load(); }, 32.0f, 1024.0f
    });
    
    params.push_back({
        "/filter/radius", "Guided filter radius.", 
        [this](const auto& v) { m_guided_radius = v.getInt(); },
        ::ParamType::INT, nullptr, [this]() { return m_guided_radius.load(); }, 1.0f, 50.0f
    });

    params.push_back({
        "/filter/eps", "Guided filter regularization (higher = more smoothing).", 
        [this](const auto& v) { m_guided_eps = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_guided_eps.load(); }, nullptr, 1.0f, 50000.0f
    });

    params.push_back({
        "/temporal/alpha", "Temporal smoothing alpha (0-1). 1=no smoothing.", 
        [this](const auto& v) { m_temporal_alpha = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_temporal_alpha.load(); }, nullptr, 0.01f, 1.0f
    });
    
    params.push_back({
        "/unsharp/amount", "Unsharp mask blend amount.", 
        [this](const auto& v) { m_unsharp_amount = v.getFloat(); },
        ::ParamType::FLOAT, [this]() { return m_unsharp_amount.load(); }, nullptr, 0.0f, 3.0f
    });
    
    return params;
}

void ProcessorGraphSeg::process(const UMat& input, UMat& output) {
    if (input.empty()) return;

    cv::Size input_size = input.size();
    int proc_res = m_process_res.load();
    cv::Mat input_mat = input.getMat(cv::ACCESS_READ);
    
    cv::Mat img_small;
    float scale = std::min(1.0f, (float)proc_res / std::max(input_mat.cols, input_mat.rows));
    if (scale < 1.0f) {
        cv::resize(input_mat, img_small, cv::Size(), scale, scale, cv::INTER_AREA);
    } else {
        img_small = input_mat;
    }
    // --- Timing ---
    double t0 = (double)cv::getTickCount();

    // Guided Filter (edge-preserving smoothing, O(N))
    cv::Mat img_smoothed;
    cv::ximgproc::guidedFilter(img_small, img_small, img_smoothed, m_guided_radius.load(), m_guided_eps.load());
    
    double t1 = (double)cv::getTickCount();
    
    // Temporal Stabilizer
    if (m_frame_acc.empty() || m_frame_acc.size() != img_smoothed.size()) {
        img_smoothed.convertTo(m_frame_acc, CV_32FC3);
    } else {
        cv::accumulateWeighted(img_smoothed, m_frame_acc, m_temporal_alpha.load());
    }
    cv::Mat stable_rgb;
    cv::convertScaleAbs(m_frame_acc, stable_rgb);

    // Unsharp mask
    cv::Mat blurred_mask;
    cv::GaussianBlur(stable_rgb, blurred_mask, cv::Size(0, 0), 3);
    cv::Mat stable_sharp_rgb;
    cv::addWeighted(stable_rgb, 1.0f + m_unsharp_amount.load(), blurred_mask, -m_unsharp_amount.load(), 0, stable_sharp_rgb);

    // Update segmenter parameters
    m_segmenter->setSigma(m_seg_sigma.load());
    m_segmenter->setK(m_seg_scale.load());
    m_segmenter->setMinSize((int)m_seg_min_size.load());

    // Graph Segmentation
    cv::Mat segments;
    m_segmenter->processImage(stable_sharp_rgb, segments); // CV_32SC1

    double t2 = (double)cv::getTickCount();

    // Find boundaries
    cv::Mat boundary_mask = cv::Mat::zeros(segments.size(), CV_8UC1);
    for (int y = 1; y < segments.rows; y++) {
        const int* row_ptr = segments.ptr<int>(y);
        const int* prev_row_ptr = segments.ptr<int>(y - 1);
        uchar* bound_ptr = boundary_mask.ptr<uchar>(y);
        for (int x = 1; x < segments.cols; x++) {
            if (row_ptr[x] != row_ptr[x - 1] || row_ptr[x] != prev_row_ptr[x]) {
                bound_ptr[x] = 255;
            }
        }
    }
    
    cv::dilate(boundary_mask, boundary_mask, cv::Mat(), cv::Point(-1, -1), 1);
    
    cv::Mat segment_mask_small;
    cv::bitwise_not(boundary_mask, segment_mask_small);
    
    // Scale results BACK UP to input_size
    cv::Mat segment_mask_full;
    if (scale < 1.0f) {
        cv::resize(segment_mask_small, segment_mask_full, input_size, 0, 0, cv::INTER_NEAREST);
    } else {
        segment_mask_full = segment_mask_small;
    }
    
    // Output mask at processing resolution for fast tracking
    segment_mask_full.copyTo(m_threshold_output);

    // Provide visualization 
    cv::Mat stable_sharp_full;
    if (scale < 1.0f) {
        cv::resize(stable_sharp_rgb, stable_sharp_full, input_size, 0, 0, cv::INTER_NEAREST);
    } else {
        stable_sharp_full = stable_sharp_rgb;
    }
    
    // Cache the scaled-up smoothed original for stats extraction
    stable_sharp_full.copyTo(m_color_src);
    
    stable_sharp_full.copyTo(m_display_output);
    
    cv::Mat boundary_disp;
    if (scale < 1.0f) {
        cv::resize(boundary_mask, boundary_disp, input_size, 0, 0, cv::INTER_NEAREST);
    } else {
        boundary_disp = boundary_mask;
    }
    
    m_display_output.setTo(cv::Scalar(0, 255, 255), boundary_disp);
    
    output = m_threshold_output;
    setMask(m_display_output);

    double t3 = (double)cv::getTickCount();
    double freq = cv::getTickFrequency();
    
    // Throttled timing output (once per second)
    static auto last_print = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_print).count() >= 1000) {
        last_print = now;
        std::cout << "[GraphSeg] filter: " << (t1 - t0) / freq * 1000.0 << "ms"
                  << "  seg: " << (t2 - t1) / freq * 1000.0 << "ms"
                  << "  post: " << (t3 - t2) / freq * 1000.0 << "ms"
                  << "  total: " << (t3 - t0) / freq * 1000.0 << "ms"
                  << "  (" << img_small.cols << "x" << img_small.rows << ")"
                  << std::endl;
    }
}

void ProcessorGraphSeg::getPixStats(AnalysisData& data) {
    if (m_color_src.empty()) return;

    std::vector<cv::UMat> layers;
    std::vector<std::string> names;
    
    cv::UMat color_clone = m_color_src.clone();
    computeFeatureLayers(color_clone, m_color_mode.load(), layers, names);
    
    measureStats(data, layers, names);
}

void ProcessorGraphSeg::analyzeAsync(
    std::chrono::time_point<std::chrono::system_clock> timestamp,
    float minsize,
    float maxsize,
    bool parents_only,
    std::function<void(AnalysisData)> onComplete)
{
    if (m_threshold_output.empty() || !m_main_pool) return;
    
    // Optimization: MOVE data instead of cloning to save bandwidth.
    cv::UMat threshold_clone = std::move(m_threshold_output);
    cv::UMat color_src = std::move(m_color_src);
    
    int mode = m_color_mode.load();
    
    m_main_pool->enqueue([this, threshold_clone, color_src, mode, timestamp, minsize, maxsize, parents_only, onComplete]() mutable {
        AnalysisData data = analyzeContour(threshold_clone, timestamp, minsize, maxsize, parents_only);
        
        if (!color_src.empty()) {
            std::vector<cv::UMat> layers;
            std::vector<std::string> names;
            
            computeFeatureLayers(color_src, mode, layers, names);
            measureStats(data, layers, names);
        }
        
        if (onComplete) onComplete(data);
    });
}
