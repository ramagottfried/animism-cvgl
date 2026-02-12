#pragma once

#include "ICVProcessor.hpp"
#include <opencv2/imgproc.hpp>
#include <atomic>

class ProcessorCanny : public ICVProcessor {
public:
    ProcessorCanny();
    ~ProcessorCanny() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    void getPixStats(AnalysisData& data) override;
    
    std::string getName() const override { return "Canny"; }


    virtual void analyzeAsync(
        std::chrono::time_point<std::chrono::system_clock> timestamp,
        float minsize,
        float maxsize,
        bool parents_only,
        std::function<void(AnalysisData)> onComplete) override;
        
    std::vector<Parameter> getParameters() override {
        std::vector<Parameter> params;
        

        params.push_back({
            "/invert", "Invert input.", 
            [this](const auto& v) { m_invert = v.getInt() > 0; },
            ParamType::BOOLEAN,
            [this]() { return m_invert.load() ? 1.0f : 0.0f; }
        });

        params.push_back({
            "/canny/min", "Set Canny min threshold.", 
            [this](const auto& v) { m_min_thresh = v.getFloat(); },
            ParamType::FLOAT,
            [this]() { return m_min_thresh.load(); }, nullptr, 0.0f, 255.0f
        });
            
        params.push_back({
            "/canny/max", "Set Canny max threshold.", 
            [this](const auto& v) { m_max_thresh = v.getFloat(); },
            ParamType::FLOAT,
            [this]() { return m_max_thresh.load(); }, 
            nullptr, 
            0.0f, 255.0f
        });

        // Separate Horizontal and Vertical Edge Masks
        params.push_back({
            "/canny/edge_mask/h", "Set horizontal pixels to trim (Left/Right).", 
            [this](const auto& v) { m_edge_mask_h = v.getInt(); },
            ParamType::INT,
            nullptr, 
            [this]() { return m_edge_mask_h.load(); }, 
            0.0f, 400.0f
        });

        params.push_back({
            "/canny/edge_mask/v", "Set vertical pixels to trim (Top/Bottom).", 
            [this](const auto& v) { m_edge_mask_v = v.getInt(); },
            ParamType::INT,
            nullptr, 
            [this]() { return m_edge_mask_v.load(); }, 
            0.0f, 400.0f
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
            "/thresh", "Set post-Canny threshold.", 
            [this](const auto& v) { m_thresh = v.getFloat(); },
            ParamType::FLOAT,
            [this]() { return (float)m_thresh.load(); }, nullptr, 0.0f, 255.0f
        });
        
        return params;
    }



private:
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
