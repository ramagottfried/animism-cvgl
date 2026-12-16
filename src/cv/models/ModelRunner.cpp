#include "cv/models/ModelRunner.hpp"
#include "params/ParameterHelpers.hpp"
#include <cstdlib>
#include <iostream>

ModelRunner::ModelRunner(std::string prefix, std::string tag, std::string path, Loaded onLoaded)
    : m_prefix(std::move(prefix)), m_tag(std::move(tag)), m_on_loaded(std::move(onLoaded)),
      m_path(std::move(path))
{
  // A default model ships in the repo; resolve it against the repo root the launcher exports.
  const char *root = std::getenv("ANIMISM_ROOT");
  if (root && *root && !m_path.empty() && m_path[0] != '/')
  {
    m_path = std::string(root) + "/" + m_path;
  }
  if (!m_path.empty())
  {
    load(m_path);
  }
}

void ModelRunner::load(const std::string &path)
{
  std::lock_guard<std::mutex> lock(m_net_mutex);
  m_loaded = false;
  try
  {
    if (path.empty())
    {
      std::cerr << "\033[1;31m[" << m_tag << "] Error: Empty model path!\033[0m" << std::endl;
      return;
    }
    // The importer follows the extension: MediaPipe publishes .tflite, most others .onnx.
    const bool tflite = path.size() >= 7 && path.compare(path.size() - 7, 7, ".tflite") == 0;
    m_net = tflite ? cv::dnn::readNetFromTFLite(path) : cv::dnn::readNetFromONNX(path);
    m_net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
    m_net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU); // Or OPENCL if available/stable

    {
      std::lock_guard<std::mutex> path_lock(m_path_mutex);
      m_path = path;
    }
    m_output_names.clear();
    for (const std::string &name : m_net.getLayerNames())
    {
      cv::Ptr<cv::dnn::Layer> layer = m_net.getLayer(name);
      if (layer)
        for (const cv::dnn::Arg &arg : layer->outputs)
          m_output_names.push_back(m_net.argName(arg));
    }
    m_loaded = true;
    std::cout << "\033[1;32m[" << m_tag << "] Loaded model: " << path << "\033[0m" << std::endl;

    if (m_on_loaded)
      m_on_loaded(m_net, m_output_names);
  }
  catch (const cv::Exception &e)
  {
    std::cerr << "\033[1;31m[" << m_tag << "] Error loading model: " << e.what() << "\033[0m"
              << std::endl;
  }
}

Parameter ModelRunner::pathParameter()
{
  return param::String(
      m_prefix + "/path", "Path to the model file (.onnx or .tflite).",
      [this]()
      {
        std::lock_guard<std::mutex> lock(m_path_mutex);
        return m_path;
      },
      [this](const std::string &s)
      {
        // Replaying the loaded path (a cue init, the settings dump) must not
        // reload the model.
        std::lock_guard<std::mutex> lock(m_path_mutex);
        if (s == m_path && !m_reload)
          return;
        m_path_pending = s;
        m_reload = true;
      });
}

void ModelRunner::tryRun(const std::function<void(cv::dnn::Net &)> &fn)
{
  // Handle model reload. Taken and cleared in one step, so a path set during the load is
  // loaded next frame rather than lost.
  std::string pending;
  bool reload = false;
  {
    std::lock_guard<std::mutex> path_lock(m_path_mutex);
    std::swap(reload, m_reload);
    pending = m_path_pending;
  }
  if (reload)
    load(pending);

  std::unique_lock<std::mutex> lock(m_net_mutex, std::try_to_lock);
  if (!lock.owns_lock())
    return;

  if (m_net.empty())
  {
    // At most once per second.
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::seconds>(now - m_last_warn).count() >= 1)
    {
      std::cerr << "\033[1;33m[" << m_tag << "] Network is empty - no model loaded\033[0m"
                << std::endl;
      m_last_warn = now;
    }
    return;
  }

  fn(m_net);
}

bool ModelRunner::forward(cv::dnn::Net &net, const std::string &output, cv::Mat &out)
{
  try
  {
    out = output.empty() ? net.forward() : net.forward(output);
    return true;
  }
  catch (const cv::Exception &e)
  {
    std::cerr << "\033[1;33m[" << m_tag << "] Forward failed for output '" << output
              << "': " << e.what() << "\033[0m" << std::endl;
    return false;
  }
}

bool ModelRunner::forwardAll(cv::dnn::Net &net, std::vector<cv::Mat> &outs)
{
  try
  {
    outs.clear();
    net.forward(outs, net.getUnconnectedOutLayersNames());
    return true;
  }
  catch (const cv::Exception &e)
  {
    std::cerr << "\033[1;33m[" << m_tag << "] Forward failed for all outputs: " << e.what()
              << "\033[0m" << std::endl;
    return false;
  }
}

void ModelRunner::withOutputs(const std::function<void(const std::vector<std::string> &)> &fn)
{
  std::lock_guard<std::mutex> lock(m_net_mutex);
  fn(m_output_names);
}
