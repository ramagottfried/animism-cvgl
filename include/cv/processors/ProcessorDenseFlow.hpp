#pragma once

#include "ICVProcessor.hpp"
#include <opencv2/video/tracking.hpp>
#include <atomic>

class ProcessorDenseFlow : public ICVProcessor {
public:
    ProcessorDenseFlow();
    ~ProcessorDenseFlow() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    void getPixStats(AnalysisData& data) override;
    std::string getName() const override { return "DenseFlow"; }

    void reset() override;

    virtual void analyzeAsync(
        std::chrono::time_point<std::chrono::system_clock> timestamp,
        float minsize,
        float maxsize,
        bool parents_only,
        std::function<void(AnalysisData)> onComplete) override;

    std::vector<Parameter> getParameters() override{
        std::vector<Parameter> params;
        
        params.push_back({
            "/flow/preset", "DIS Preset (0: Ultrafast, 1: Fast, 2: Medium).", 
            [this](const auto& v) { 
                int p = v.getInt();
                if(p < 0) p = 0; if(p > 2) p = 2;
                m_preset = p;
            },
            ParamType::INT, nullptr, [this]() { return m_preset.load(); }, 0.0f, 2.0f
        });

        params.push_back({
            "/gauss/sigma", "Set Gaussian blur sigma.", 
            [this](const auto& v) { 
                m_gauss_sigma = v.getInt(); 
                m_gauss_ksize = m_gauss_sigma * 5; 
            },
            ParamType::INT, nullptr, [this]() { return m_gauss_sigma.load(); }, 0.0f, 20.0f
        });

        params.push_back({
            "/erosion", "Set erosion size.", 
            [this](const auto& v) { 
                setKernel(m_erosion_size, m_er_element, v.getInt()); 
            },
            ParamType::INT, nullptr, [this]() { return m_erosion_size.load(); }, 0.0f, 10.0f
        });
            
        params.push_back({
            "/dilation", "Set dilation size.", 
            [this](const auto& v) { 
                setKernel(m_dilation_size, m_di_element, v.getInt()); 
            },
            ParamType::INT, nullptr, [this]() { return m_dilation_size.load(); }, 0.0f, 10.0f
        });

        params.push_back({
            "/thresh", "Set Flow Magnitude Threshold.", 
            [this](const auto& v) { m_thresh = v.getFloat(); },
            ParamType::FLOAT,
            [this]() { return (float)m_thresh.load(); }, nullptr, 0.0f, 50.0f
        });

        return params;
    }



private:
    cv::Ptr<cv::DISOpticalFlow> m_dense_flow;
    
    cv::UMat m_prev_frame;
    cv::UMat m_resized;
    
    // output for contour analysis
    cv::UMat m_threshold_output;

    // display / internal
    cv::UMat m_display_output;
    
    // pixel stats channels
    cv::UMat m_flow;
    cv::UMat m_sob; 
    
    // Params
    std::atomic<bool> m_invert{false};
    std::atomic<double> m_thresh{30.0}; // Flow magnitude threshold
    std::atomic<int> m_preset{0}; // 0 = Ultrafast
    int m_current_preset = -1; // Internal tracking to trigger update
    
    // Blur for input
    std::atomic<int> m_gauss_sigma{3};
    std::atomic<int> m_gauss_ksize{15};
    
    // Morph - GUARDED BY MUTEX
    mutable std::mutex m_mutex;
    cv::Mat m_er_element;
    cv::Mat m_di_element;
    std::atomic<int> m_erosion_size{0};
    std::atomic<int> m_dilation_size{0};
    
    void setKernel(std::atomic<int>& target_size_atomic, cv::Mat& target_mat, int new_size);
    

};
