#pragma once

#include "cv/processors/ICVProcessor.hpp"
#include "params/ParameterHelpers.hpp"
#include <opencv2/video/tracking.hpp>
#include <atomic>

class ProcessorDenseFlow : public ICVProcessor {
public:
    ProcessorDenseFlow();
    ~ProcessorDenseFlow() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    std::string getName() const override { return "DenseFlow"; }

    void reset() override;

    /**
     * @brief The five flow layers, from DIS flow (CV_32FC2, pixels per frame, image y down):
     * flow_x, flow_y (fraction of the frame per frame, y up, the centroid_x/y frame), magnitude
     * (same units), divergence (+ = expanding), curl (+ = counter-clockwise on screen). Divergence
     * and curl are per frame, from the pixel-space flow. No masks set.
     */
    static std::vector<StatLayer> computeFlowLayers(const cv::UMat& flow);


    std::vector<Parameter> getParameters() override{
        return {
            param::Int(
                "/cv/denseflow/preset", "DIS Preset (0: Ultrafast, 1: Fast, 2: Medium).",
                [this] { return m_preset.load(); },
                [this](int p)
                {
                    if(p < 0) p = 0; if(p > 2) p = 2;
                    m_preset = p;
                },
                0.0f, 2.0f),
            param::Bool(
                "/cv/denseflow/gpu",
                "Compute the flow on the GPU (OpenCL) instead of the CPU.",
                [this] { return m_gpu.load(); }, [this](bool on) { m_gpu = on; }),
            param::Int(
                "/cv/denseflow/gauss/sigma", "Set Gaussian blur sigma.",
                [this] { return m_gauss_sigma.load(); },
                [this](int v)
                {
                    m_gauss_sigma = v;
                    m_gauss_ksize = m_gauss_sigma * 5;
                },
                0.0f, 20.0f),
            param::Int(
                "/cv/denseflow/erosion", "Set erosion size.",
                [this] { return m_erosion_size.load(); },
                [this](int v) { setKernel(m_erosion_size, m_er_element, v); }, 0.0f, 10.0f),
            param::Int(
                "/cv/denseflow/dilation", "Set dilation size.",
                [this] { return m_dilation_size.load(); },
                [this](int v) { setKernel(m_dilation_size, m_di_element, v); }, 0.0f, 10.0f),
            param::Float("/cv/denseflow/thresh", "Set Flow Magnitude Threshold.", m_thresh, 0.0f,
                         50.0f),
        };
    }



private:
    AnalysisInput analysisInput() override;
    cv::Ptr<cv::DISOpticalFlow> m_dense_flow;
    
    cv::UMat m_prev_frame;
    cv::UMat m_resized;
    
    // output for contour analysis
    cv::UMat m_threshold_output;

    // display / internal
    cv::UMat m_display_output;
    
    // pixel stats channels
    cv::UMat m_flow;
    cv::UMat m_gray; // unblurred, for the focus layers
    
    // Params
    std::atomic<bool> m_invert{false};
    std::atomic<double> m_thresh{30.0}; // Flow magnitude threshold
    std::atomic<int> m_preset{0}; // 0 = Ultrafast
    int m_current_preset = -1; // Internal tracking to trigger update
    std::atomic<bool> m_gpu{false}; // where the flow runs; off = CPU
    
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
