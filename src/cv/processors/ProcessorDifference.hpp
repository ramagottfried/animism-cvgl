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
            param::Bool("/cv/difference/invert", "Invert the mask.", m_invert),
            param::Int(
                "/cv/difference/gauss/sigma", "Set Gaussian blur sigma.",
                [this] { return m_gauss_sigma.load(); },
                [this](int v)
                {
                    m_gauss_sigma = v;
                    m_gauss_ksize = m_gauss_sigma * 5;
                },
                0.0f, 20.0f),
            param::Int(
                "/cv/difference/erosion", "Set erosion size.",
                [this] { return m_erosion_size.load(); },
                [this](int v) { setKernel(m_erosion_size, m_er_element, v); }, 0.0f, 10.0f),
            param::Int(
                "/cv/difference/dilation", "Set dilation size.",
                [this] { return m_dilation_size.load(); },
                [this](int v) { setKernel(m_dilation_size, m_di_element, v); }, 0.0f, 10.0f),
            param::Float("/cv/difference/thresh", "Set threshold for diff mask.", m_thresh, 0.0f,
                         255.0f),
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

    
    // Parameters
    std::atomic<bool> m_invert{false};
    std::atomic<float> m_thresh{30.0f};
    
    // Gaussian Blur
    std::atomic<int> m_gauss_sigma{0};
    std::atomic<int> m_gauss_ksize{0};
    
    // Morphology - GUARDED BY MUTEX
    mutable std::mutex m_mutex;
    cv::Mat m_er_element;
    cv::Mat m_di_element;
    std::atomic<int> m_erosion_size{0};
    std::atomic<int> m_dilation_size{0};
    
    void setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size);
    

    

};
