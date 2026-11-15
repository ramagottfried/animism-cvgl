#pragma once

#include "ICVProcessor.hpp"
#include <opencv2/imgproc.hpp>
#include <atomic>

class ProcessorTextureEnergy : public ICVProcessor {
public:
    ProcessorTextureEnergy();
    ~ProcessorTextureEnergy() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    void getPixStats(AnalysisData& data) override;
    
    std::string getName() const override { return "Texture Energy"; }

        
    std::vector<Parameter> getParameters() override;

private:
    AnalysisJob takeAnalysisJob() override;
    // Internal Output
    cv::UMat m_threshold_output;
    cv::UMat m_color_src;
    
    // Parameters
    std::atomic<int> m_color_mode{2};
    std::atomic<float> m_sigma{5.0f};
    std::atomic<float> m_thresh{30.0f};
    std::atomic<bool> m_invert{false};
    
    // Morphology
    std::atomic<int> m_erosion_size{0};
    std::atomic<int> m_dilation_size{0};
};
