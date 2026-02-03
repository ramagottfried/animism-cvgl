#pragma once

#include "ICVProcessor.hpp"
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
        std::vector<Parameter> params;

        params.push_back({
            "/analysis/color_mode", 
            "Set color space (0=BGR, 1=HLS, 2=Lab)", 
            [this](const auto& v) { m_color_mode = v.getInt(); },
            ParamType::INT,
            nullptr,
            [this]() { return m_color_mode.load(); },
            0.0f, 2.0f
        });

        params.push_back({
            "/invert", 
            "Invert the threshold image.", 
            [this](const auto& v) { m_invert = v.getInt() > 0; },
            ParamType::BOOLEAN,
            [this]() { return m_invert.load() ? 1.0f : 0.0f; }
        });

        params.push_back({
            "/gauss/sigma", 
            "Set Gaussian blur sigma.", 
            [this](const auto& v) { 
                m_gauss_sigma = v.getInt(); 
                m_gauss_ksize = m_gauss_sigma * 5; 
            },
            ParamType::INT,
            nullptr,
            [this]() { return m_gauss_sigma.load(); },
            0.0f, 20.0f
        });
        
        // Alias for backwards compatibility
        params.push_back({
            "/gauss_sigma", 
            "Set Gaussian blur sigma (alias).", 
            [this](const auto& v) { 
                m_gauss_sigma = v.getInt(); 
                m_gauss_ksize = m_gauss_sigma * 5; 
            },
            ParamType::INT,
            nullptr,
            [this]() { return m_gauss_sigma.load(); },
            0.0f, 20.0f
        });
        
        params.push_back({
            "/erosion", 
            "Set erosion size.", 
            [this](const auto& v) { 
                setKernel(m_erosion_size, m_er_element, v.getInt()); 
            },
            ParamType::INT,
            nullptr,
            [this]() { return m_erosion_size.load(); },
            0.0f, 10.0f
        });
            
        params.push_back({
            "/dilation", 
            "Set dilation size.", 
            [this](const auto& v) { 
                 setKernel(m_dilation_size, m_di_element, v.getInt()); 
            },
            ParamType::INT,
            nullptr,
            [this]() { return m_dilation_size.load(); },
            0.0f, 10.0f
        });

        params.push_back({
            "/thresh", 
            "Set the threshold value.", 
            [this](const auto& v) { m_thresh = v.getFloat(); },
            ParamType::FLOAT,
            [this]() { return (float)m_thresh.load(); },
            nullptr,
            0.0f, 255.0f
        });
        
        return params;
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
