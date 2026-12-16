#pragma once

#include "cv/models/ModelDescription.hpp"
#include "cv/models/ModelInput.hpp"
#include "cv/models/ModelKinds.hpp"
#include "cv/models/ModelRunner.hpp"
#include "cv/processors/ICVProcessor.hpp"
#include "params/ParameterHelpers.hpp"
#include <atomic>
#include <chrono>

// models/<name>.json of decoder.kind "image": a network block at the top level, and
// decoder.channel.
struct ImageDescription
{
  std::string name;
  NetworkBlock net;
  int channel = 0;
};

// nullopt, with `error` one line naming the key, on a refusal.
std::optional<ImageDescription> parseImageDescription(const ModelFile &f, std::string &error);

/**
 * @class ProcessorImageModel
 * @brief A described network (models/<name>.json, decoder kind "image") whose output channel is a
 * mask: the mask, resized to the frame, is an 8-bit stat layer named <name>; thresholded at
 * /cv/<name>/threshold it is the image contours are found in (docs/ml-models-plan.md R7, R8).
 * Publishes the thresholded image as "mask" and the soft mask as "display".
 */
class ProcessorImageModel : public ICVProcessor
{
public:
  explicit ProcessorImageModel(ImageDescription d);
  ~ProcessorImageModel() override = default;

  void process(const cv::UMat &input, cv::UMat &output) override;

  std::string getName() const override
  {
    return m_desc.name;
  }

  // Empty when the network loaded and its input and output fit an image model.
  const std::string &problem() const
  {
    return m_problem;
  }

  std::vector<Parameter> getParameters() override
  {
    return {
        param::Int("/cv/" + m_desc.name + "/threshold",
                   "Contours are found where the " + m_desc.name + " mask is above this (0-255).",
                   m_threshold, 0, 255)};
  }

private:
  AnalysisInput analysisInput() override;

  // The load callback fills m_problem and m_input while m_runner is constructed; no path setting
  // is offered, so the network never reloads and they are read-only after that. Camera thread
  // only, except m_threshold, which OSC sets.
  ImageDescription m_desc;
  std::string m_problem = "the network did not load";
  ModelInput m_input;
  std::atomic<int> m_threshold{128};
  cv::UMat m_mask, m_threshold_output;
  std::chrono::steady_clock::time_point m_last_warn{};

  // Last: its constructor loads the network and calls back into the members above.
  ModelRunner m_runner;
};

// The table's factory for kind "image".
std::unique_ptr<ICVProcessor> makeImageModel(const ModelFile &f, ModelProblem &p);
