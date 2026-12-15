#ifdef WITH_CUDA
#include "opencv2/cudaarithm.hpp"
#include "opencv2/cudaoptflow.hpp"
#endif

#include "cv/CVPipeline.hpp"
#include "params/ParameterHelpers.hpp"
#include <chrono>
#include <cstdio>
#include <opencv2/imgproc.hpp>
#include <opencv2/core/ocl.hpp>
#include <algorithm>
#include <iostream>
#include <sstream>

// Processors
#include "cv/processors/ProcessorBasic.hpp"
#include "cv/processors/ProcessorDifference.hpp"
#include "cv/processors/ProcessorCanny.hpp"
#include "cv/processors/ProcessorDenseFlow.hpp"
#include "cv/processors/ProcessorTextureSynthesis.hpp"
#include "cv/processors/ProcessorGraphSeg.hpp"
#include "cv/processors/ProcessorSEEDS.hpp"
#include "cv/processors/ProcessorTextureEnergy.hpp"
#include "cv/processors/ProcessorImageModel.hpp"
#include "cv/models/ModelDescription.hpp"
#include <filesystem>

using namespace cv;
using namespace std;
using namespace Eigen;

CVPipeline::CVPipeline(const std::vector<std::string> &model_folders)
{
  cv::ocl::setUseOpenCL(true);

  m_thread_pool = std::make_unique<ThreadPool>(4);

  printf("cv optimization %i\n", cv::useOptimized());

  // Initialize Processors. The key is what /cv/process selects by; order only sets the GUI
  // list.
  auto add = [this](const std::string& key, std::unique_ptr<ICVProcessor> p) {
    m_processor_keys.push_back(key);
    m_processors.push_back(std::move(p));
  };
  add("basic", std::make_unique<ProcessorBasic>());
  add("difference", std::make_unique<ProcessorDifference>());
  add("canny", std::make_unique<ProcessorCanny>());
  add("denseflow", std::make_unique<ProcessorDenseFlow>());
  add("texturesynthesis", std::make_unique<ProcessorTextureSynthesis>());
  add("graphseg", std::make_unique<ProcessorGraphSeg>());
  add("seeds", std::make_unique<ProcessorSEEDS>());
  add("textureenergy", std::make_unique<ProcessorTextureEnergy>());

  // Described image models (models/<name>.json): each loads now, so a wrong description or a
  // network that will not load shows at boot.
  std::string folder_list;
  for (const std::string& f : model_folders)
    folder_list += (folder_list.empty() ? "" : ", ") + f;
  const std::vector<ModelDescription> descriptions = findModelDescriptions(
      model_folders, std::set<std::string>(m_processor_keys.begin(), m_processor_keys.end()));
  std::string not_fetched, loaded;
  for (const ModelDescription& d : descriptions)
  {
    if (!std::filesystem::exists(d.model))
    {
      not_fetched +=
          (not_fetched.empty() ? "" : ", ") + std::filesystem::path(d.model).filename().string();
      continue;
    }
    auto refuse = [&](const std::string& problem)
    {
      std::cerr << "\033[1;31m[CVPipeline] " << d.file << ": " << problem << "; not loaded\033[0m"
                << std::endl;
    };
    if (d.kind == ModelDescription::Kind::Movenet)
    {
      auto model = std::make_unique<PointsModel>(d);
      if (!model->problem().empty())
      {
        refuse(model->problem());
        continue;
      }
      m_points_models.push_back(std::move(model));
    }
    else
    {
      auto proc = std::make_unique<ProcessorImageModel>(d);
      if (!proc->problem().empty())
      {
        refuse(proc->problem());
        continue;
      }
      add(d.name, std::move(proc));
    }
    loaded += (loaded.empty() ? "" : ", ") + d.name;
  }
  if (!not_fetched.empty())
    std::cerr << "\033[1;33m[CVPipeline] not fetched: " << not_fetched
              << "; run scripts/fetch_models.py\033[0m" << std::endl;
  if (!loaded.empty())
    std::cout << "[CVPipeline] models: " << loaded << " (" << folder_list << ")" << std::endl;
  if (descriptions.empty() && !model_folders.empty())
    std::cout << "[CVPipeline] no model descriptions in " << folder_list << std::endl;

  m_running = {m_processors[0].get()};
}


std::vector<Parameter> CVPipeline::getStrategyParams()
{
  std::vector<std::string> choices{"none"};
  choices.insert(choices.end(), m_processor_keys.begin(), m_processor_keys.end());
  std::vector<std::string> model_choices{"none"};
  for (const auto &m : m_points_models) model_choices.push_back(m->name());
  return {
    param::Choice("/cv/process",
        "The CV processors to run, by name, separated by spaces: the first finds the contours, "
        "every one's layers are measured over them. \"none\" runs nothing (passthrough).",
        std::move(choices),
        [this]() { return processNames(); },
        [this](const std::string &names) { setProcess(names); }),
    param::Choice("/cv/models",
        "The points models to run, by name, separated by spaces (models/<name>.json of a points "
        "kind). \"none\" runs none.",
        std::move(model_choices),
        [this]() { return modelNames(); },
        [this](const std::string &names) { setModels(names); })
  };
}

std::string CVPipeline::modelNames() const
{
  std::lock_guard<std::mutex> lock(m_select_lock);
  std::string names;
  for (const auto &m : m_points_models)
  {
    if (!m->selected()) continue;
    if (!names.empty()) names += ' ';
    names += m->name();
  }
  return names.empty() ? "none" : names;
}

void CVPipeline::setModels(const std::string &names)
{
  auto refuse = [&](const std::string &why)
  {
    std::cerr << "\033[1;31m[CVPipeline] /cv/models \"" << names << "\": " << why << "\033[0m"
              << std::endl;
  };

  std::set<std::string> listed;
  bool none = false;
  std::istringstream words(names);
  std::string key;
  while (words >> key)
  {
    if (key == "none")
    {
      none = true;
      continue;
    }
    if (std::find(m_processor_keys.begin(), m_processor_keys.end(), key) != m_processor_keys.end())
    {
      refuse("\"" + key + "\" is an image processor: /cv/process");
      return;
    }
    const bool known = std::any_of(m_points_models.begin(), m_points_models.end(),
                                   [&](const auto &m) { return m->name() == key; });
    if (!known)
    {
      std::string all = "none";
      for (const auto &m : m_points_models) all += ", " + m->name();
      refuse("no points model \"" + key + "\". Known: " + all);
      return;
    }
    listed.insert(key);
  }
  if (none && !listed.empty())
  {
    refuse("\"none\" runs nothing, so it cannot be listed with others");
    return;
  }
  std::lock_guard<std::mutex> lock(m_select_lock);
  for (const auto &m : m_points_models) m->setSelected(listed.count(m->name()) > 0);
}

bool CVPipeline::isRunning(const ICVProcessor *proc) const
{
  std::lock_guard<std::mutex> lock(m_select_lock);
  return std::find(m_running.begin(), m_running.end(), proc) != m_running.end();
}

std::string CVPipeline::processNames() const
{
  std::lock_guard<std::mutex> lock(m_select_lock);
  std::string names;
  for (ICVProcessor *proc : m_running)
  {
    for (size_t i = 0; i < m_processors.size(); ++i)
    {
      if (m_processors[i].get() != proc) continue;
      if (!names.empty()) names += ' ';
      names += m_processor_keys[i];
    }
  }
  return names.empty() ? "none" : names;
}

void CVPipeline::setProcess(const std::string &names)
{
  auto refuse = [&](const std::string &why)
  {
    std::cerr << "\033[1;31m[CVPipeline] /cv/process \"" << names << "\": " << why << "\033[0m"
              << std::endl;
  };

  std::vector<ICVProcessor *> running;
  bool none = false;
  std::istringstream words(names);
  std::string key;
  while (words >> key)
  {
    if (key == "none")
    {
      none = true;
      continue;
    }
    ICVProcessor *proc = nullptr;
    for (size_t i = 0; i < m_processor_keys.size(); ++i)
      if (m_processor_keys[i] == key) proc = m_processors[i].get();
    if (!proc)
    {
      if (std::any_of(m_points_models.begin(), m_points_models.end(),
                      [&](const auto &m) { return m->name() == key; }))
      {
        refuse("\"" + key + "\" is a points model: /cv/models");
        return;
      }
      std::string known = "none";
      for (const auto &k : m_processor_keys) known += ", " + k;
      refuse("no processor \"" + key + "\". Known: " + known);
      return;
    }
    // A name listed twice runs once.
    if (std::find(running.begin(), running.end(), proc) == running.end()) running.push_back(proc);
  }
  if (none && !running.empty())
  {
    refuse("\"none\" runs nothing, so it cannot be listed with others");
    return;
  }
  if (running.size() > 1)
  {
    for (size_t i = 0; i < m_processors.size(); ++i)
    {
      ICVProcessor *proc = m_processors[i].get();
      if (proc->runsAlone() && std::find(running.begin(), running.end(), proc) != running.end())
      {
        refuse("\"" + m_processor_keys[i] +
               "\" runs alone: its image is not the camera frame's size");
        return;
      }
    }
  }
  selectProcessors(std::move(running));
}

// A cue may send the same list again, which is no change. Only a different first processor is:
// it finds the contours.
void CVPipeline::selectProcessors(std::vector<ICVProcessor *> running)
{
  std::lock_guard<std::mutex> lock(m_select_lock);
  ICVProcessor *before = m_running.empty() ? nullptr : m_running.front();
  ICVProcessor *after = running.empty() ? nullptr : running.front();
  m_running = std::move(running);
  if (after != before)
  {
    m_n_processor_changes.fetch_add(1);
    ++m_n_tracking_restarts;
  }
}

std::vector<StatLayer>
CVPipeline::statLayers(const std::vector<ICVProcessor::AnalysisInput> &inputs, int color_mode)
{
  std::vector<StatLayer> all;
  for (const auto &input : inputs)
  {
    if (!input.layers) continue;
    for (auto &layer : input.layers(color_mode))
    {
      bool taken = std::any_of(all.begin(), all.end(),
                               [&](const StatLayer &l) { return l.name == layer.name; });
      if (!taken) all.push_back(std::move(layer));
    }
  }
  return all;
}


CvTexMap CVPipeline::preprocess(const cv::UMat &input_frame,
                                const std::vector<ICVProcessor *> &running,
                                const std::set<std::string> &in_use)
{
    // A processor coming back after others (or after passthrough) must not compare its first
    // frame against one from before the switch.
    for (ICVProcessor *proc : running)
        if (std::find(m_last_running.begin(), m_last_running.end(), proc) == m_last_running.end())
            proc->reset();
    m_last_running = running;

    if (running.empty()) return {};

    float scale = m_resize.load();
    if (scale <= 0.0f) scale = 1.0f;

    cv::UMat resized_input;
    if (scale < 0.99f) {
        cv::resize(input_frame, resized_input, cv::Size(), scale, scale, cv::INTER_AREA);
    } else {
        resized_input = input_frame;
    }

    // The first one's textures are the ones returned; the others publish nothing.
    static const std::set<std::string> no_textures;
    CvTexMap textures;
    for (size_t i = 0; i < running.size(); ++i)
    {
        cv::UMat output;
        CvTexMap made = running[i]->run(resized_input, output, i == 0 ? in_use : no_textures);
        if (i == 0) textures = std::move(made);
    }
    return textures;
}


void CVPipeline::stampResult(AnalysisData &data, const FrameStamp &s)
{
    data.frame_time = s.frame_time;
    data.n_processor_changes = s.n_processor_changes;
    data.n_tracking_restarts = s.n_tracking_restarts;
    data.frame_interval = s.frame_interval;
    data.aspect = s.aspect;
}

void CVPipeline::analyzeFrame(const FrameStamp &stamp, const std::vector<ICVProcessor *> &running)
{
    // Called only by processFrame, under m_process_lock, so seq order is frame order.
    if (m_shutting_down || !m_thread_pool) return;

    // Check congestion BEFORE taking the processor's buffers, so a dropped frame leaves them alone
    if (m_thread_pool->queue_size() >= kMaxQueuedFrames) {
        // Drop this frame's analysis entirely to prevent queue buildup
        static std::atomic<int> dropped_count{0};
        static std::atomic<std::chrono::steady_clock::time_point> last_warn_time{std::chrono::steady_clock::time_point{}};

        dropped_count++;
        auto now = std::chrono::steady_clock::now();
        auto last = last_warn_time.load();

        if (now - last > std::chrono::seconds(1)) {
            int count = dropped_count.exchange(0);
            last_warn_time.store(now);
            std::cout << "[WARN] Dropped " << count << " frame(s) - analysis queue full (size: "
                      << m_thread_pool->queue_size() << ")" << std::endl;
        }
        return;
    }

    std::vector<ICVProcessor::AnalysisInput> inputs;
    for (ICVProcessor *proc : running)
    {
        inputs.push_back(proc->analysisInput());
        // The first finds the contours: with no image from it there is no result for this frame,
        // and the others keep their buffers.
        if (inputs.front().threshold.empty()) return;
    }

    const uint64_t seq = ++m_frame_seq;
    m_thread_pool->enqueue([this, inputs = std::move(inputs), stamp, seq]() mutable {
        if (m_shutting_down) return;
        // Passthrough (no processor) has no input, so an empty image and an empty result
        AnalysisData data =
            m_contours.analyzeContours(inputs.empty() ? cv::UMat() : inputs.front().threshold);
        ContourSet::measureStats(data, statLayers(inputs, m_color_mode));
        stampResult(data, stamp);
        processResult(seq, std::move(data));
    });
}

// On the thread that made the result: the geometry callback (for display), then the tracking
// gate.
void CVPipeline::processResult(uint64_t seq, AnalysisData data)
{
    if (m_shutting_down) return;
    if (m_geometry_callback) m_geometry_callback(data);
    if (m_shutting_down) return;
    m_tracking.offer(seq, std::move(data));
}

void CVPipeline::runTracking(AnalysisData &data)
{
    if (m_shutting_down) return;
    m_contours.measureShapes(data);
    m_contours.track(data);
    for (const auto &m : m_points_models) data.point_sets.push_back(m->latest());
    if (m_mapping_callback) m_mapping_callback(std::move(data));
}


std::vector<Parameter> CVPipeline::getParameters()
{
    std::vector<Parameter> params = m_contours.getParameters();
    params.push_back(
        param::Int("/cv/color_mode",
            "Color space of the contours' pixel stats (0=BGR, 1=HLS, 2=Lab)",
            m_color_mode, 0.0f, 2.0f));
    params.push_back(
        param::Trigger("/cv/track/reset",
            "Restart tracking from the next frame tracked; open contours get note-offs.",
            [this]() {
                std::lock_guard<std::mutex> lock(m_select_lock);
                ++m_n_tracking_restarts;
            }));
    return params;
}

void CVPipeline::stop() {
    m_shutting_down = true;
    for (const auto &m : m_points_models) m->stop();
}

bool CVPipeline::processFrame(cv::UMat frame, int camera_id,
                         std::chrono::system_clock::time_point frame_timestamp, bool analyze)
{
  // Preprocess and Analyze (protected by m_process_lock)
  // using try_to_lock ensures we simply drop frames if the CV engine is busy,
  // rather than blocking the camera driver or causing race conditions.
  std::unique_lock<std::mutex> cv_lock(m_process_lock, std::try_to_lock);
  if (!cv_lock.owns_lock())
    return false;

  // Processor change count, tracking restart count and processors read together: see m_select_lock.
  // The analysis runs on the processors that preprocessed this frame even if /cv/process lands in
  // between.
  FrameStamp stamp;
  stamp.frame_time = frame_timestamp;
  std::vector<ICVProcessor *> running;
  {
    std::lock_guard<std::mutex> sl(m_select_lock);
    stamp.n_processor_changes = m_n_processor_changes.load();
    stamp.n_tracking_restarts = m_n_tracking_restarts;
    running = m_running;
  }
  // Every accepted frame moves the interval, analysed or not: a flow value spans the gap since
  // the previous accepted frame.
  stamp.frame_interval =
      m_prev_frame_time
          ? std::chrono::duration<double>(frame_timestamp - *m_prev_frame_time).count()
          : 0.0;
  m_prev_frame_time = frame_timestamp;
  stamp.aspect = frame.rows > 0 ? (double)frame.cols / frame.rows : 0.0;
  std::set<std::string> in_use;
  {
    std::lock_guard<std::mutex> wl(m_textures_in_use_lock);
    in_use = m_textures_in_use;
  }
  if (!m_shutting_down && !frame.empty())
    for (const auto &m : m_points_models) m->offer(frame);

  CvTexMap textures = CVPipeline::preprocess(frame, running, in_use);

  // Taken under the CV lock so the analysis frame matches the analysis input.
  if (!frame.empty())
  {
    std::unique_lock<std::mutex> lock(m_frame_lock);
    m_frame_back = frame;
    m_frame_back_time = frame_timestamp;
    m_frame_back_camera = camera_id;
    m_textures_back = CvTexSet{frame_timestamp, std::move(textures)};
  }

  signalFrameReady();

  if (analyze)
  {
    analyzeFrame(stamp, running);
  }
  return true;
}

void CVPipeline::shutdownWorkers()
{
  // The destructor joins the analysis threads. The contour pool is idle by then.
  for (const auto &m : m_points_models) m->stop();
  m_thread_pool.reset();
}

bool CVPipeline::swapFrameBuffers()
{
  // GL thread. Swaps the buffers if a new frame is ready.
  std::unique_lock<std::mutex> lock(m_frame_lock);
  if (m_frame_ready_to_swap.exchange(false))
  {
    std::swap(m_frame_front, m_frame_back);
    std::swap(m_frame_front_time, m_frame_back_time);
    std::swap(m_frame_front_camera, m_frame_back_camera);
    std::swap(m_textures_front, m_textures_back);
    return true;
  }
  return false;
}

std::chrono::system_clock::time_point CVPipeline::analysisFrameTime() const
{
  return m_frame_front_time;
}

int CVPipeline::analysisFrameCamera() const
{
  return m_frame_front_camera;
}

const cv::UMat &CVPipeline::analysisFrame() const
{
  return m_frame_front;
}

void CVPipeline::signalFrameReady()
{
  // Camera thread, lock-free.
  m_frame_ready_to_swap = true;
}

void CVPipeline::setTexturesInUse(std::set<std::string> in_use)
{
  std::lock_guard<std::mutex> lock(m_textures_in_use_lock);
  m_textures_in_use = std::move(in_use);
}

std::vector<std::string> CVPipeline::texNames() const
{
  std::set<std::string> names{"mask"};
  for (const auto &p : m_processors)
    for (const auto &n : p->texNames())
      names.insert(n);
  return {names.begin(), names.end()};
}
