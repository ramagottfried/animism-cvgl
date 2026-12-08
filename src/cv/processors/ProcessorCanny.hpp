#pragma once

#include "cv/processors/ICVProcessor.hpp"
#include "params/ParameterHelpers.hpp"
#include <opencv2/imgproc.hpp>
#include <atomic>

class ProcessorCanny : public ICVProcessor {
public:
    ProcessorCanny();
    ~ProcessorCanny() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    
    std::string getName() const override { return "Canny"; }


        
    std::vector<Parameter> getParameters() override {
        return {
            param::Bool("/cv/invert", "Invert input.", m_invert),
            param::Float("/cv/canny/min", "Set Canny min threshold.", m_min_thresh, 0.0f, 255.0f),
            param::Float("/cv/canny/max", "Set Canny max threshold.", m_max_thresh, 0.0f, 255.0f),

            // Separate Horizontal and Vertical Edge Masks
            param::Int("/cv/canny/edge_mask/h", "Set horizontal pixels to trim (Left/Right).",
                       m_edge_mask_h, 0.0f, 400.0f),
            param::Int("/cv/canny/edge_mask/v", "Set vertical pixels to trim (Top/Bottom).",
                       m_edge_mask_v, 0.0f, 400.0f),
            param::Int(
                "/cv/gauss/sigma", "Set Gaussian blur sigma.",
                [this] { return m_gauss_sigma.load(); },
                [this](int v)
                {
                    m_gauss_sigma = v;
                    m_gauss_ksize = m_gauss_sigma * 5;
                },
                0.0f, 20.0f),
            param::Float("/cv/thresh", "Set post-Canny threshold.", m_thresh, 0.0f, 255.0f),
        };
    }


private:
    AnalysisInput analysisInput() override;
    // output for contour analysis
    cv::UMat m_threshold_output;

    // display / internal
    cv::UMat m_edge_output;
    
    // pixel stats channels
    cv::UMat m_resized;
    
    // Parameters
    // Legacy Canny used shared params for logic AFTER Canny (Blur->Thresh)
    std::atomic<float> m_min_thresh{50.0f};
    std::atomic<float> m_max_thresh{150.0f};
    
    std::atomic<bool> m_invert{false}; // Legacy invert happens on src_gray
    std::atomic<double> m_thresh{100.0}; // Threshold after Canny
    
    std::atomic<int> m_gauss_sigma{5};
    std::atomic<int> m_gauss_ksize{25};
    
    std::atomic<int> m_edge_mask_h{0};
    std::atomic<int> m_edge_mask_v{25};
    

};
