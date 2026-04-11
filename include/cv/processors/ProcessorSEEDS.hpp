#pragma once

#include "ICVProcessor.hpp"
#include <opencv2/imgproc.hpp>
#include <atomic>
#include <opencv2/ximgproc.hpp>

class ProcessorSEEDS : public ICVProcessor {
public:
    ProcessorSEEDS();
    ~ProcessorSEEDS() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    void getPixStats(AnalysisData& data) override;
    
    std::string getName() const override { return "SEEDS Superpixels"; }

    virtual void analyzeAsync(
        std::chrono::time_point<std::chrono::system_clock> timestamp,
        float minsize,
        float maxsize,
        bool parents_only,
        std::function<void(AnalysisData)> onComplete) override;
        
    std::vector<Parameter> getParameters() override;

    struct SpStats {
        double count = 0;
        double sum[4] = {0,0,0,0};
        double sq_sum[4] = {0,0,0,0};
        double min_val[4] = {999999, 999999, 999999, 999999};
        double max_val[4] = {-999999, -999999, -999999, -999999};
    };

private:
    cv::UMat m_threshold_output;
    cv::UMat m_color_src;
    
    // Cached Stats for Async
    std::vector<SpStats> m_cached_stats;
    std::vector<int> m_cached_parent;
    cv::Mat m_cached_labels;
    std::vector<std::string> m_cached_names;
    
    // Parameters
    std::atomic<int> m_color_mode{2};
    std::atomic<int> m_num_superpixels{200};
    std::atomic<int> m_num_levels{4};
    std::atomic<int> m_num_iterations{4};
    
    // RAG Merging Parameters
    std::atomic<float> m_merge_thresh{20.0f};
    std::atomic<float> m_weight_color{1.0f};
    std::atomic<float> m_weight_texture{1.0f};
    
    // Cached SEEDS object dimensions (to detect when we need to recreate)
    int m_cached_width = 0;
    int m_cached_height = 0;
    int m_cached_channels = 0;
    int m_cached_num_superpixels = 0;
    int m_cached_num_levels = 0;
    
    cv::Ptr<cv::ximgproc::SuperpixelSEEDS> m_seeds;
    cv::Ptr<cv::CLAHE> m_clahe;
    
    // Temporal smoothing: previous frame's normalized seam distances
    std::vector<float> m_prev_seam_dl, m_prev_seam_da, m_prev_seam_db;
    std::vector<int> m_prev_seam_count;
    int m_prev_seam_size = 0;
};
