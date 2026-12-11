#pragma once

#include "cv/processors/ICVProcessor.hpp"
#include <opencv2/imgproc.hpp>
#include <atomic>
#include <opencv2/ximgproc.hpp>

class ProcessorSEEDS : public ICVProcessor {
public:
    ProcessorSEEDS();
    ~ProcessorSEEDS() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    
    std::string getName() const override { return "SEEDS Superpixels"; }

        
    std::vector<Parameter> getParameters() override;

private:
    AnalysisInput analysisInput() override;
    cv::UMat m_threshold_output;
    cv::UMat m_color_src;
    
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
