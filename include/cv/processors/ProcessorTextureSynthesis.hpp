#pragma once

#include "ICVProcessor.hpp"
#include <opencv2/dnn.hpp>
#include <atomic>
#include <mutex>

class ProcessorTextureSynthesis : public ICVProcessor {
public:
    ProcessorTextureSynthesis();
    ~ProcessorTextureSynthesis() override = default;

    void process(const cv::UMat& input, cv::UMat& output) override;
    void getPixStats(AnalysisData& data) override;
    std::string getName() const override { 
        return m_model_loaded ? "TextureSynthesis (ONNX) ✓" : "TextureSynthesis (ONNX) ✗ NO MODEL"; 
    }

    void reset() override;

    std::vector<Parameter> getParameters() override {
        std::vector<Parameter> params;

        // Model Path
        params.push_back({
            "/model/path", "Path to ONNX model file.",
            [this](const auto& v) { 
                m_model_path_pending = v.template get<std::string>(); 
                m_reload_model = true;
            },
            ParamType::STRING, nullptr, 
            [this]() { return m_model_path; } // String Getter
        });
        
        // Output Layer Index (Slider)
        // Access m_layer_names safely requires lock?
        // Note: m_layer_names only changes on model load.
        // We will lock to be safe and consistent with m_layer_name update.
        params.push_back({
            "/model/layer/index", "Select output layer by index.",
            [this](const auto& v) { 
                std::lock_guard<std::mutex> lock(m_net_mutex);
                int max_layers = m_layer_names.empty() ? 0 : (int)m_layer_names.size() - 1;
                
                int idx = v.getInt();
                if (idx >= 0 && (size_t)idx < m_layer_names.size()) {
                    m_layer_index = idx;
                    m_layer_name = m_layer_names[idx];
                }
            },
            ParamType::INT, nullptr, 
            [this]() { 
                // Getting size for range might strictly need lock but typically safe (vector ptr read)
                // But this getter runs every frame for OSC query?
                // Just return index.
                return m_layer_index.load(); 
            }, 
            0.0f, 100.0f // Max range is dynamic, but we set fixed here for safety. Ideally dynamic logic elsewhere.
        });

        // Output Layer Name (Read-Only Display mostly)
        params.push_back({
            "/model/layer", "Active layer name (updates with slider).",
            [this](const auto& v) { 
                std::lock_guard<std::mutex> lock(m_net_mutex);
                m_layer_name = v.template get<std::string>(); 
            },
            ParamType::STRING, nullptr, 
            [this]() { 
                std::lock_guard<std::mutex> lock(m_net_mutex);
                return m_layer_name; 
            } 
        });

        // Input Dimensions
        params.push_back({
            "/model/width", "Input Width (e.g. 256, 512).",
            [this](const auto& v) { m_input_width = v.getInt(); },
            ParamType::INT, nullptr, [this]() { return m_input_width.load(); }, 64.0f, 1024.0f
        });

        params.push_back({
            "/model/height", "Input Height (e.g. 256, 512).",
            [this](const auto& v) { m_input_height = v.getInt(); },
            ParamType::INT, nullptr, [this]() { return m_input_height.load(); }, 64.0f, 1024.0f
        });
        
        // Intensity/Scaling
        params.push_back({
            "/model/scale", "Scalar multiplier for output visualization.",
            [this](const auto& v) { m_output_scale = v.getFloat(); },
            ParamType::FLOAT, [this]() { return m_output_scale.load(); }, nullptr, 0.1f, 10.0f
        });
        
        // Threshold for Contour Detection
        params.push_back({
            "/model/threshold", "Threshold for binary output (0=off, 1-255=threshold value).",
            [this](const auto& v) { m_threshold = v.getInt(); },
            ParamType::INT, nullptr, [this]() { return m_threshold.load(); }, 0.0f, 255.0f
        });

        return params;
    }

private:
    cv::dnn::Net m_net;
    std::string m_model_path = "/Users/rgottfri/Documents/dev/animism-cvgl/models/mobilenet_v3_features.onnx"; // Set via UI or config
    std::string m_layer_name;
    
    // Layer Selection Support
    std::vector<std::string> m_layer_names;
    std::atomic<int> m_layer_index{0};

    // Thread safety for model loading vs processing
    std::mutex m_net_mutex;
    
    // Pending changes
    std::string m_model_path_pending;
    std::atomic<bool> m_reload_model{false};
    std::atomic<bool> m_model_loaded{false};
    
    // Parameters
    std::atomic<int> m_input_width{256};
    std::atomic<int> m_input_height{256};
    std::atomic<float> m_output_scale{1.0f};
    std::atomic<int> m_threshold{0};

    virtual void analyzeAsync(
        std::chrono::time_point<std::chrono::system_clock> timestamp,
        float minsize,
        float maxsize,
        bool parents_only,
        std::function<void(AnalysisData)> onComplete) override;

    // Internal buffers
    cv::UMat m_resized;
    cv::UMat m_display_output;
    cv::UMat m_last_output; // For stats
    cv::UMat m_threshold_output; // For contours
    
    void loadModel(const std::string& path);
};
