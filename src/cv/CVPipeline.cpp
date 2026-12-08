#ifdef WITH_CUDA
#include "opencv2/cudaarithm.hpp"
#include "opencv2/cudaoptflow.hpp"
#endif

// #include "opencv2/video/tracking.hpp" // Now in ProcessorDenseFlow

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

// Constructor Implementation
CVPipeline::CVPipeline()
{
  cv::ocl::setUseOpenCL(true);

  m_thread_pool = std::make_unique<ThreadPool>(4); // Frame-level parallelism
  m_contour_thread_pool =
      std::make_unique<ThreadPool>(8); // Contour-level parallelism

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

  // Inject the contour pool
  for(auto& p : m_processors) {
      p->setThreadPools(m_contour_thread_pool.get());
  }

  // Set default active processor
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
        //get
        [this]() -> std::string {
          int i = m_use_preprocess.load();
          return i < 0 ? "none" : m_processor_keys[i];
        },
        //set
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
  m_use_preprocess = index;
  std::lock_guard<std::mutex> lock(m_select_lock);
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

    // Passthrough publishes nothing.
    if (!proc) return {};

    float scale = m_resize.load();
    if (scale <= 0.0f) scale = 1.0f;

    cv::UMat resized_input;
    if (scale < 0.99f) { // Float epsilon safeish check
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
    const float minsize = m_minsize, maxsize = m_maxsize;
    const bool parents_only = m_parents_only;
    m_thread_pool->enqueue([this, proc, input = std::move(input), stamp, seq, minsize, maxsize,
                            parents_only]() mutable {
        if (m_shutting_down) return;
        // Passthrough (no processor) makes an empty result
        AnalysisData data =
            proc ? proc->analyzeContours(input.threshold, minsize, maxsize, parents_only)
                 : AnalysisData{};
        if (input.stats) input.stats(data);
        stampResult(data, stamp);
        processResult(seq, proc, std::move(data));
    });
}

// On the thread that made the result: the geometry callback (for display), then the tracking
// gate.
void CVPipeline::processResult(uint64_t seq, ICVProcessor *proc, AnalysisData data)
{
    if (m_shutting_down) return;
    if (m_geometry_callback) m_geometry_callback(data);
    if (m_shutting_down) return;
    m_tracking.offer(seq, TrackingItem{proc, std::move(data)});
}

void CVPipeline::runTracking(TrackingItem &item)
{
    if (m_shutting_down) return;
    // m_n_tracking_restarts_applied is touched only here; the gate runs one item at a time. The
    // first tracked frame after a restart is tracked against empty history: all note-ons, no
    // note-offs.
    if (item.proc && item.data.n_tracking_restarts != m_n_tracking_restarts_applied)
        item.proc->resetTracking();
    if (item.proc) {
        item.proc->measureShapes(item.data);
        item.proc->track(item.data);
    }
    m_n_tracking_restarts_applied = item.data.n_tracking_restarts;
    if (m_mapping_callback) m_mapping_callback(std::move(item.data));
}


std::vector<Parameter> CVPipeline::getParameters()
{
    // Tracking Parameters - now synchronized to processors
    return {
        param::Float("/cv/track_radius", "Tracking search radius (normalized 0-1)",
            [this]() { return (float)m_track_radius; },
            [this](float val) {
                m_track_radius = val;
                // Propagate to all processors (or just active)
                for(auto& p : m_processors) p->setTrackRadius(val);
            },
            0.0f, 1.0f),
        param::Float("/cv/min_size", "Minimum contour size", m_minsize, 0.0f, 1.0f),
        param::Float("/cv/max_size", "Maximum contour size", m_maxsize, 0.0f, 1.0f),
        param::Bool("/cv/parents_only", "Only track parent contours", m_parents_only),
        param::Trigger("/cv/track/reset",
            "Restart tracking from the next frame tracked; open contours get note-offs.",
            [this]() {
                std::lock_guard<std::mutex> lock(m_select_lock);
                ++m_n_tracking_restarts;
            }),
    };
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

  // Update Back Buffer (Locked - fast)
  // We do this inside the CV lock to ensure the analysis frame matches analysis input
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
  // Nullify the contour pool in processors so they don't use a dangling pointer to it while we
  // are destroying it. Without it, measureShapes measures nothing.
  for (auto &p : m_processors)
  {
    if (p)
      p->setThreadPools(nullptr);
  }

  if (m_thread_pool)
  {
    m_thread_pool.reset(); // Destructor joins threads
  }
  if (m_contour_thread_pool)
  {
    m_contour_thread_pool.reset();
  }
}

bool CVPipeline::swapFrameBuffers()
{
  // This is called by the GL thread.
  // It acquires the lock and, if a new frame is ready, swaps the buffers.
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
  // The GL thread reads from the front buffer, which it now owns.
  return m_frame_front;
}

void CVPipeline::signalFrameReady()
{
  // The camera thread calls this (lock-free) to signal it's done writing.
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
