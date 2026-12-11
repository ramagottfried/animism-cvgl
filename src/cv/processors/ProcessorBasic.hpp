#pragma once

#include "cv/processors/ICVProcessor.hpp"
#include "params/ParameterHelpers.hpp"
#include <opencv2/imgproc.hpp>
#include <atomic>

class ProcessorBasic : public ICVProcessor {
public:
    ProcessorBasic();
    ~ProcessorBasic() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    std::string getName() const override { return "Standard"; }



    
    std::vector<Parameter> getParameters() override
    {
        auto gauss_sigma_set = [this](int v)
        {
            m_gauss_sigma = v;
            m_gauss_ksize = m_gauss_sigma * 5;
        };
        auto gauss_sigma_get = [this]() { return m_gauss_sigma.load(); };

        return {
            param::Bool("/cv/basic/invert", "Invert the threshold image.", m_invert),
            param::Int("/cv/basic/gauss/sigma", "Set Gaussian blur sigma.", gauss_sigma_get,
                       gauss_sigma_set, 0.0f, 20.0f),
            param::Int(
                "/cv/basic/erosion", "Set erosion size.", [this] { return m_erosion_size.load(); },
                [this](int v) { setKernel(m_erosion_size, m_er_element, v); }, 0.0f, 10.0f),
            param::Int(
                "/cv/basic/dilation", "Set dilation size.",
                [this] { return m_dilation_size.load(); },
                [this](int v) { setKernel(m_dilation_size, m_di_element, v); }, 0.0f, 10.0f),
            param::Float("/cv/basic/thresh", "Set the threshold value.", m_thresh, 0.0f, 255.0f),
        };
    }



private:
    AnalysisInput analysisInput() override;
    void setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size);
    
    // Parameters: atomic scalars, written by param setters and read on the cv thread.
    std::atomic<bool> m_invert{false};
    std::atomic<double> m_thresh{100.0};
    
    // Blur
    std::atomic<int> m_gauss_sigma{5};
    std::atomic<int> m_gauss_ksize{25}; // sigma * 5
    
    // Morph - GUARDED BY MUTEX
    mutable std::mutex m_mutex;
    cv::Mat m_er_element;
    cv::Mat m_di_element;
    std::atomic<int> m_erosion_size{0};
    std::atomic<int> m_dilation_size{0};
    
    // Buffers (Internal state)
    
    // output for contour analysis
    cv::UMat m_threshold_output; 

    // pixel stats channels
    cv::UMat m_src_color_sized;
    
};
