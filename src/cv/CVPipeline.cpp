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
#include <iostream>

// Processors
#include "cv/processors/ProcessorBasic.hpp"
#include "cv/processors/ProcessorDifference.hpp"
#include "cv/processors/ProcessorCanny.hpp"
#include "cv/processors/ProcessorDenseFlow.hpp"
#include "cv/processors/ProcessorTextureSynthesis.hpp"
#include "cv/processors/ProcessorGraphSeg.hpp"
#include "cv/processors/ProcessorSEEDS.hpp"
#include "cv/processors/ProcessorTextureEnergy.hpp"

using namespace cv;
using namespace std;
using namespace Eigen;

CVPipeline::CVPipeline()
{
  cv::ocl::setUseOpenCL(true);

  m_thread_pool = std::make_unique<ThreadPool>(4);

  printf("cv optimization %i\n", cv::useOptimized());

  // Initialize Processors. The key is what /cv/use/preprocess selects by; order only sets the GUI
  // list.
  auto add = [this](const char* key, std::unique_ptr<ICVProcessor> p) {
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

  m_active_processor = m_processors[0].get();
}


std::vector<Parameter> CVPipeline::getStrategyParams()
{
  std::vector<std::string> choices{"none"};
  choices.insert(choices.end(), m_processor_keys.begin(), m_processor_keys.end());
  return {
    param::Choice("/cv/use/preprocess", 
        "Select the CV processor by name, or \"none\" for passthrough.",
        std::move(choices),
        [this]() -> std::string {
          int i = m_use_preprocess.load();
          return i < 0 ? "none" : m_processor_keys[i];
        },
        [this](const std::string &key) {
          if (key == "none") {
            selectProcessor(-1, nullptr);
            return;
          }
          for (size_t i = 0; i < m_processor_keys.size(); ++i) {
            if (m_processor_keys[i] == key) {
              selectProcessor((int)i, m_processors[i].get());
              return;
            }
          }
          std::string known = "none";
          for (const auto& k : m_processor_keys) known += ", " + k;
          std::cerr << "\033[1;31m[CVPipeline] /cv/use/preprocess: no processor \"" << key
                    << "\". Known: " << known << "\033[0m" << std::endl;
        })
  };
}

// Re-selecting the current processor (a cue that sends the same /cv/use/preprocess) is not a
// change.
void CVPipeline::selectProcessor(int index, ICVProcessor* proc)
{
  std::lock_guard<std::mutex> lock(m_select_lock);
  m_use_preprocess = index;
  if (m_active_processor.exchange(proc) != proc)
  {
    m_n_processor_changes.fetch_add(1);
    ++m_n_tracking_restarts;
  }
}


CvTexMap CVPipeline::preprocess(const cv::UMat &input_frame, ICVProcessor *proc,
                            const std::set<std::string> &in_use)
{
    // A processor coming back after another (or after passthrough) must not compare its first
    // frame against one from before the switch.
    if (proc && proc != m_last_proc) proc->reset();
    m_last_proc = proc;

    if (!proc) return {};

    float scale = m_resize.load();
    if (scale <= 0.0f) scale = 1.0f;

    cv::UMat resized_input;
    if (scale < 0.99f) {
        cv::resize(input_frame, resized_input, cv::Size(), scale, scale, cv::INTER_AREA);
    } else {
        resized_input = input_frame;
    }

    cv::UMat output;
    return proc->run(resized_input, output, in_use);
}


void CVPipeline::stampResult(AnalysisData &data, const FrameStamp &s)
{
    data.frame_time = s.frame_time;
    data.n_processor_changes = s.n_processor_changes;
    data.n_tracking_restarts = s.n_tracking_restarts;
    data.frame_interval = s.frame_interval;
    data.aspect = s.aspect;
}

void CVPipeline::analyzeFrame(const FrameStamp &stamp, ICVProcessor *proc)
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

    ICVProcessor::AnalysisInput input =
        proc ? proc->analysisInput() : ICVProcessor::AnalysisInput{};
    if (proc && input.threshold.empty()) return; // no result for this frame

    const uint64_t seq = ++m_frame_seq;
    m_thread_pool->enqueue([this, input = std::move(input), stamp, seq]() mutable {
        if (m_shutting_down) return;
        // Passthrough (no processor) has an empty input, so an empty result
        AnalysisData data = m_contours.analyzeContours(input.threshold);
        if (input.layers) ContourSet::measureStats(data, input.layers(m_color_mode));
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

  // Processor change count, tracking restart count and processor read together: see m_select_lock.
  // The analysis runs on the processor that preprocessed this frame even if /cv/use/preprocess
  // lands in between.
  FrameStamp stamp;
  stamp.frame_time = frame_timestamp;
  ICVProcessor *proc;
  {
    std::lock_guard<std::mutex> sl(m_select_lock);
    stamp.n_processor_changes = m_n_processor_changes.load();
    stamp.n_tracking_restarts = m_n_tracking_restarts;
    proc = m_active_processor.load();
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
  CvTexMap textures = CVPipeline::preprocess(frame, proc, in_use);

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
    analyzeFrame(stamp, proc);
  }
  return true;
}

void CVPipeline::shutdownWorkers()
{
  // The destructor joins the analysis threads. The contour pool is idle by then.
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
