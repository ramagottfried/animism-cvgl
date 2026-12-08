#pragma once

#include "cv/processors/ICVProcessor.hpp"
#include "params/ParameterHelpers.hpp"
#include <opencv2/video/background_segm.hpp>
#include <atomic>

class ProcessorDifference : public ICVProcessor {
public:
    ProcessorDifference();
    ~ProcessorDifference() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    
    std::string getName() const override { return "Difference"; }


    void reset() override;
    std::vector<Parameter> getParameters() override {
        return {
            param::Int("/cv/color_mode", "Set color space (0=BGR, 1=HLS, 2=Lab)",
                       m_color_mode, 0.0f, 2.0f),
            param::Bool("/cv/invert", "Invert the mask.", m_invert),
            param::Int(
                "/cv/gauss/sigma", "Set Gaussian blur sigma.",
                [this] { return m_gauss_sigma.load(); },
                [this](int v)
                {
                    m_gauss_sigma = v;
                    m_gauss_ksize = m_gauss_sigma * 5;
                },
                0.0f, 20.0f),
            param::Int(
                "/cv/erosion", "Set erosion size.", [this] { return m_erosion_size.load(); },
                [this](int v) { setKernel(m_erosion_size, m_er_element, v); }, 0.0f, 10.0f),
            param::Int(
                "/cv/dilation", "Set dilation size.", [this] { return m_dilation_size.load(); },
                [this](int v) { setKernel(m_dilation_size, m_di_element, v); }, 0.0f, 10.0f),
            param::Float("/cv/thresh", "Set threshold for diff mask.", m_thresh, 0.0f, 255.0f),
        };
    }



private:
    AnalysisInput analysisInput() override;
    // State
    cv::UMat m_prev_frame;
    
    // Buffers
    // output for contour analysis
    cv::UMat m_threshold_output; 

    // pixel stats channels
    cv::UMat m_resized; // Often used as base for color/gray
    cv::UMat m_diff;

    std::atomic<int> m_color_mode{2}; // Lab by default
    
    // Parameters (Shared names with Basic)
    std::atomic<bool> m_invert{false};
    std::atomic<float> m_thresh{30.0f};
    
    // Gaussian Blur
    std::atomic<int> m_gauss_sigma{0};
    std::atomic<int> m_gauss_ksize{0};
    
    // Learning rate?
    std::atomic<double> m_learningRate{-1.0}; // -1 = auto
    
    // Morphology - GUARDED BY MUTEX
    mutable std::mutex m_mutex;
    cv::Mat m_er_element;
    cv::Mat m_di_element;
    std::atomic<int> m_erosion_size{0};
    std::atomic<int> m_dilation_size{0};
    
    void setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size);
    

    

};
