#pragma once

#include "ICVProcessor.hpp"
#include <opencv2/imgproc.hpp>
#include <atomic>
#include <opencv2/ximgproc/segmentation.hpp>
#include <opencv2/ximgproc/edge_filter.hpp>

class ProcessorGraphSeg : public ICVProcessor {
public:
    ProcessorGraphSeg();
    ~ProcessorGraphSeg() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    void getPixStats(AnalysisData& data) override;
    
    std::string getName() const override { return "GraphSeg (Felzenszwalb)"; }

    virtual void analyzeAsync(
        std::chrono::time_point<std::chrono::system_clock> timestamp,
        float minsize,
        float maxsize,
        bool parents_only,
        std::function<void(AnalysisData)> onComplete) override;
        
    std::vector<Parameter> getParameters() override;

private:
    // Internal Output
    cv::UMat m_threshold_output;
    cv::UMat m_display_output;
    cv::UMat m_color_src;
    
    // Accumulator for temporal stabilization
    cv::Mat m_frame_acc;

    // Parameters
    std::atomic<bool> m_invert{false}; 
    std::atomic<int> m_process_res{160};
    std::atomic<int> m_color_mode{2};
    
    // Guided Filter (edge-preserving, O(N) complexity)
    std::atomic<int> m_guided_radius{8};
    std::atomic<float> m_guided_eps{1000.0f};
    
    // Temporal Smoothing
    std::atomic<float> m_temporal_alpha{0.3f};
    
    // Graph Segmentation (Felzenszwalb)
    std::atomic<float> m_seg_scale{200.0f};
    std::atomic<float> m_seg_sigma{0.5f};
    std::atomic<float> m_seg_min_size{50.0f};
    
    // Unsharp mask
    std::atomic<float> m_unsharp_amount{1.5f};
    
    cv::Ptr<cv::ximgproc::segmentation::GraphSegmentation> m_segmenter;
};
