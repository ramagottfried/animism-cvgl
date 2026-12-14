#pragma once

#include "cv/models/ModelRunner.hpp"
#include "cv/processors/ICVProcessor.hpp"
#include "params/ParameterHelpers.hpp"
#include <atomic>

class ProcessorTextureSynthesis : public ICVProcessor
{
public:
  ProcessorTextureSynthesis();
  ~ProcessorTextureSynthesis() override = default;

  void process(const cv::UMat &input, cv::UMat &output) override;
  std::string getName() const override
  {
    return m_runner.loaded() ? "TextureSynthesis (ONNX) ✓" : "TextureSynthesis (ONNX) ✗ NO MODEL";
  }

  void reset() override;

  std::vector<Parameter> getParameters() override
  {
    return {
        // Model Path
        m_runner.pathParameter(),

        // Output Layer Index (Slider)
        // The layer setters lock through withOutputs, to match m_layer_name.
        param::Int(
            "/cv/texturesynthesis/layer/index", "Select output layer by index.",
            [this]() { return m_layer_index.load(); },
            [this](int idx)
            {
              m_runner.withOutputs(
                  [&](const std::vector<std::string> &names)
                  {
                    if (idx >= 0 && (size_t)idx < names.size())
                    {
                      m_layer_index = idx;
                      m_layer_name = names[idx];
                    }
                  });
            },
            0.0f, 100.0f), // fixed range; the real maximum depends on the loaded model

        // Output Layer Name (Read-Only Display mostly)
        param::String(
            "/cv/texturesynthesis/layer", "Active layer name (updates with slider).",
            [this]()
            {
              std::string name;
              m_runner.withOutputs([&](const std::vector<std::string> &) { name = m_layer_name; });
              return name;
            },
            [this](const std::string &s)
            { m_runner.withOutputs([&](const std::vector<std::string> &) { m_layer_name = s; }); }),

        // Input Dimensions
        param::Int("/cv/texturesynthesis/width", "Input Width (e.g. 256, 512).", m_input_width,
                   64.0f, 1024.0f),
        param::Int("/cv/texturesynthesis/height", "Input Height (e.g. 256, 512).", m_input_height,
                   64.0f, 1024.0f),

        // Intensity/Scaling
        param::Float("/cv/texturesynthesis/scale", "Scalar multiplier for output visualization.",
                     m_output_scale, 0.1f, 10.0f),

        // Threshold for Contour Detection
        param::Int("/cv/texturesynthesis/threshold",
                   "Threshold for binary output (0=off, 1-255=threshold value).", m_threshold, 0.0f,
                   255.0f),

        // Channel Selection
        param::Int("/cv/texturesynthesis/channel",
                   "View channel (-1=combined, 0+=specific channel).", m_channel, -1.0f, 512.0f),

        // Combine Mode (when channel == -1)
        param::Int("/cv/texturesynthesis/mode", "Combine mode (0=max, 1=mean, 2=argmax).",
                   m_combine_mode, 0.0f, 2.0f),

        // Spatial Blur
        param::Float("/cv/texturesynthesis/blur", "Spatial blur sigma on feature map (0=off).",
                     m_blur_sigma, 0.0f, 20.0f),
    };
  }

  bool runsAlone() const override
  {
    return true;
  }

private:
  AnalysisInput analysisInput() override;

  // Guarded by m_runner's network lock (withOutputs, tryRun, the load callback).
  std::string m_layer_name;
  std::atomic<int> m_layer_index{0};

  // Parameters
  std::atomic<int> m_input_width{256};
  std::atomic<int> m_input_height{256};
  std::atomic<float> m_output_scale{1.0f};
  std::atomic<int> m_threshold{0};
  std::atomic<int> m_channel{-1};        // -1 = combined, 0+ = specific channel
  std::atomic<int> m_combine_mode{0};    // 0=max, 1=mean, 2=argmax
  std::atomic<float> m_blur_sigma{0.0f}; // spatial smoothing

  // Internal buffers
  cv::UMat m_resized;
  cv::UMat m_display_output;
  cv::UMat m_last_output;      // For stats
  cv::UMat m_threshold_output; // For contours

  // Last: its constructor loads the model and calls back into the members above.
  ModelRunner m_runner;
};
