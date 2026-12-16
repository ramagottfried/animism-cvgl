#pragma once

#include "params/IControllable.hpp"
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <opencv2/dnn.hpp>
#include <string>
#include <vector>

/**
 * @class ModelRunner
 * @brief Runs one network (.onnx or .tflite, by extension) for whoever holds it (a processor
 * today; a points model later, docs/ml-models-plan.md R1). Owns the network and its lock, the
 * "<prefix>/path" setting and its deferred reload, and the loaded model's output names. What goes
 * into the network and what is made of its output is the holder's.
 *
 * Threads: the path setting may be set and read on any thread; the load happens on the thread
 * that calls tryRun (or in the constructor). tryRun is called from one thread at a time.
 * Lock order: the network lock, then the path lock.
 */
class ModelRunner
{
public:
  /// Called under the network lock right after a model loads, with the network and its output
  /// names. An output name is a layer's output tensor ("/0/0.0/Conv_output_0"), which is what
  /// net.forward(name) takes; getLayerNames()' node names ("/0/0.0/Conv") it refuses. It runs
  /// inside load's try, after the network counts as loaded: a callback that throws leaves the
  /// network loaded, so a callback catches its own exceptions.
  using Loaded =
      std::function<void(cv::dnn::Net &net, const std::vector<std::string> &outputNames)>;

  /**
   * @param prefix   address prefix of the path setting, e.g. "/cv/texturesynthesis"
   * @param tag      name in log lines, e.g. "TextureSynthesis"
   * @param path     model file to load now; relative = under $ANIMISM_ROOT; empty = none
   * @param onLoaded see Loaded. Runs from this constructor too, so a holder that passes one
   *                 declares the runner after every member the callback touches.
   */
  ModelRunner(std::string prefix, std::string tag, std::string path, Loaded onLoaded = {});

  ModelRunner(const ModelRunner &) = delete;
  ModelRunner &operator=(const ModelRunner &) = delete;

  /// "<prefix>/path". A new path loads at the next tryRun; the loaded path set again does not.
  Parameter pathParameter();

  /// False until a load succeeds, and from the start of each load until it succeeds.
  bool loaded() const
  {
    return m_loaded.load();
  }

  /**
   * @brief Loads a pending path first, then calls fn with the network locked. Skips fn when the
   * lock is held elsewhere (withOutputs) or no network is loaded (warning at most once a second).
   */
  void tryRun(const std::function<void(cv::dnn::Net &)> &fn);

  /// net.forward(output), or net.forward() when output is empty. False, with a warning, if it
  /// threw.
  bool forward(cv::dnn::Net &net, const std::string &output, cv::Mat &out);

  /// Every output of the network in its order: net.forward(outs,
  /// net.getUnconnectedOutLayersNames()). False, with the same warning as forward, if it threw.
  bool forwardAll(cv::dnn::Net &net, std::vector<cv::Mat> &outs);

  /// Calls fn with the network locked (waiting for a load to finish) and the output names.
  void withOutputs(const std::function<void(const std::vector<std::string> &)> &fn);

private:
  void load(const std::string &path);

  const std::string m_prefix;
  const std::string m_tag;
  const Loaded m_on_loaded;

  std::mutex m_net_mutex; // guards m_net and m_output_names
  cv::dnn::Net m_net;
  std::vector<std::string> m_output_names;
  std::atomic<bool> m_loaded{false};

  std::mutex m_path_mutex; // guards the three below
  std::string m_path;      // the loaded path (or the default before its load)
  std::string m_path_pending;
  bool m_reload = false;

  std::chrono::steady_clock::time_point m_last_warn =
      std::chrono::steady_clock::now(); // tryRun's thread
};
