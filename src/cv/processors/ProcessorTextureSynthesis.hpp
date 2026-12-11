#pragma once

#include "cv/processors/ICVProcessor.hpp"
#include "params/ParameterHelpers.hpp"
#include <opencv2/dnn.hpp>
#include <atomic>
#include <mutex>

class ProcessorTextureSynthesis : public ICVProcessor {
public:
    ProcessorTextureSynthesis();
    ~ProcessorTextureSynthesis() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    std::string getName() const override { 
        return m_model_loaded ? "TextureSynthesis (ONNX) ✓" : "TextureSynthesis (ONNX) ✗ NO MODEL"; 
    }

    void reset() override;

    std::vector<Parameter> getParameters() override {
        return {
            // Model Path
            param::String(
                "/cv/texturesynthesis/path", "Path to ONNX model file.",
                [this]()
                {
                    std::lock_guard<std::mutex> lock(m_path_mutex);
                    return m_model_path;
                },
                [this](const std::string &s)
                {
                    // Replaying the loaded path (a cue init, the settings dump) must not
                    // reload the model.
                    std::lock_guard<std::mutex> lock(m_path_mutex);
                    if (s == m_model_path && !m_reload_model)
                        return;
                    m_model_path_pending = s;
                    m_reload_model = true;
                }),

            // Output Layer Index (Slider)
            // m_layer_names only changes on model load; the setter locks to match m_layer_name.
            param::Int(
                "/cv/texturesynthesis/layer/index", "Select output layer by index.",
                [this]() { return m_layer_index.load(); },
                [this](int idx)
                {
                    std::lock_guard<std::mutex> lock(m_net_mutex);
                    if (idx >= 0 && (size_t)idx < m_layer_names.size()) {
                        m_layer_index = idx;
                        m_layer_name = m_layer_names[idx];
                    }
                },
                0.0f, 100.0f), // fixed range; the real maximum depends on the loaded model

            // Output Layer Name (Read-Only Display mostly)
            param::String(
                "/cv/texturesynthesis/layer", "Active layer name (updates with slider).",
                [this]()
                {
                    std::lock_guard<std::mutex> lock(m_net_mutex);
                    return m_layer_name;
                },
                [this](const std::string &s)
                {
                    std::lock_guard<std::mutex> lock(m_net_mutex);
                    m_layer_name = s;
                }),

            // Input Dimensions
            param::Int("/cv/texturesynthesis/width", "Input Width (e.g. 256, 512).", m_input_width,
                       64.0f, 1024.0f),
            param::Int("/cv/texturesynthesis/height", "Input Height (e.g. 256, 512).",
                       m_input_height, 64.0f, 1024.0f),

            // Intensity/Scaling
            param::Float("/cv/texturesynthesis/scale",
                         "Scalar multiplier for output visualization.", m_output_scale, 0.1f,
                         10.0f),

            // Threshold for Contour Detection
            param::Int("/cv/texturesynthesis/threshold",
                       "Threshold for binary output (0=off, 1-255=threshold value).", m_threshold,
                       0.0f, 255.0f),

            // Channel Selection
            param::Int("/cv/texturesynthesis/channel",
                       "View channel (-1=combined, 0+=specific channel).", m_channel, -1.0f,
                       512.0f),

            // Combine Mode (when channel == -1)
            param::Int("/cv/texturesynthesis/mode", "Combine mode (0=max, 1=mean, 2=argmax).",
                       m_combine_mode, 0.0f, 2.0f),

            // Spatial Blur
            param::Float("/cv/texturesynthesis/blur", "Spatial blur sigma on feature map (0=off).",
                         m_blur_sigma, 0.0f, 20.0f),
        };
    }

    bool runsAlone() const override { return true; }

private:
    AnalysisInput analysisInput() override;
    cv::dnn::Net m_net;
    std::string m_model_path = "models/mobilenet_v3_features.onnx"; // relative = under $ANIMISM_ROOT; set via UI
    std::string m_layer_name;
    
    // Layer Selection Support
    std::vector<std::string> m_layer_names;
    std::atomic<int> m_layer_index{0};

    // Thread safety for model loading vs processing
    std::mutex m_net_mutex;
    
    // Pending changes. m_path_mutex guards these and m_model_path: the setter and getter run on
    // any thread, the load on the cv thread. Lock order: m_net_mutex -> m_path_mutex.
    std::mutex m_path_mutex;
    std::string m_model_path_pending;
    bool m_reload_model = false;
    std::atomic<bool> m_model_loaded{false};
    
    // Parameters
    std::atomic<int> m_input_width{256};
    std::atomic<int> m_input_height{256};
    std::atomic<float> m_output_scale{1.0f};
    std::atomic<int> m_threshold{0};
    std::atomic<int> m_channel{-1};       // -1 = combined, 0+ = specific channel
    std::atomic<int> m_combine_mode{0};   // 0=max, 1=mean, 2=argmax
    std::atomic<float> m_blur_sigma{0.0f}; // spatial smoothing


    // Internal buffers
    cv::UMat m_resized;
    cv::UMat m_display_output;
    cv::UMat m_last_output; // For stats
    cv::UMat m_threshold_output; // For contours
    
    void loadModel(const std::string& path);
};
