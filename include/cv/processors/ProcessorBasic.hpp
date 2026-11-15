#pragma once

#include "ICVProcessor.hpp"
#include "ParameterHelpers.hpp"
#include <opencv2/imgproc.hpp>
#include <atomic>

class ProcessorBasic : public ICVProcessor {
public:
    ProcessorBasic();
    ~ProcessorBasic() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    void getPixStats(AnalysisData& data) override;
    std::string getName() const override { return "Standard"; }


    virtual void analyzeAsync(
        std::chrono::time_point<std::chrono::system_clock> timestamp,
        float minsize,
        float maxsize,
        bool parents_only,
        std::function<void(AnalysisData)> onComplete) override;

    
    std::vector<Parameter> getParameters() override
    {
        auto gauss_sigma_set = [this](int v)
        {
            m_gauss_sigma = v;
            m_gauss_ksize = m_gauss_sigma * 5;
        };
        auto gauss_sigma_get = [this]() { return m_gauss_sigma.load(); };

        return {
            param::Int("/analysis/color_mode", "Set color space (0=BGR, 1=HLS, 2=Lab)",
                       m_color_mode, 0.0f, 2.0f),
            param::Bool("/invert", "Invert the threshold image.", m_invert),
            param::Int("/gauss/sigma", "Set Gaussian blur sigma.", gauss_sigma_get,
                       gauss_sigma_set, 0.0f, 20.0f),
            // Alias for backwards compatibility
            param::Int("/gauss_sigma", "Set Gaussian blur sigma (alias).", gauss_sigma_get,
                       gauss_sigma_set, 0.0f, 20.0f),
            param::Int(
                "/erosion", "Set erosion size.", [this] { return m_erosion_size.load(); },
                [this](int v) { setKernel(m_erosion_size, m_er_element, v); }, 0.0f, 10.0f),
            param::Int(
                "/dilation", "Set dilation size.", [this] { return m_dilation_size.load(); },
                [this](int v) { setKernel(m_dilation_size, m_di_element, v); }, 0.0f, 10.0f),
            param::Float("/thresh", "Set the threshold value.", m_thresh, 0.0f, 255.0f),
        };
    }



private:
    void setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size);
    
    // Parameters
    // std::atomic is useful if we ever multithread parameter updates vs processing,
    // though typically param updates happen on main thread and process on cv thread.
    // For now, simple types are fine as long as writes are atomic-ish or guarded.
    // Using atomic for scalars to be safe.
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
    cv::UMat m_sob;
    
    std::atomic<int> m_color_mode{2}; // Lab
};
