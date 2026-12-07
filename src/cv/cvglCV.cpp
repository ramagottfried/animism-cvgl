#ifdef WITH_CUDA
#include "opencv2/cudaarithm.hpp"
#include "opencv2/cudaoptflow.hpp"
#endif

// #include "opencv2/video/tracking.hpp" // Now in ProcessorDenseFlow

#include "cvglCV.hpp"
#include "ParameterHelpers.hpp"
// #include "cvglMainProcess.hpp"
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
cvglCV::cvglCV()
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

  // Inject Thread Pools
  for(auto& p : m_processors) {
      p->setThreadPools(m_thread_pool.get(), m_contour_thread_pool.get());
  }

  // Set default active processor
  m_active_processor = m_processors[0].get();
}


std::vector<Parameter> cvglCV::getStrategyParams()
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
          std::cerr << "\033[1;31m[cvglCV] /cv/use/preprocess: no processor \"" << key
                    << "\". Known: " << known << "\033[0m" << std::endl;
        })
  };
}

// Re-selecting the current processor (a cue that sends the same /cv/use/preprocess) is not a
// change.
void cvglCV::selectProcessor(int index, ICVProcessor* proc)
{
  m_use_preprocess = index;
  std::lock_guard<std::mutex> lock(m_select_lock);
  if (m_active_processor.exchange(proc) != proc)
  {
    m_processor_generation.fetch_add(1);
    ++m_track_epoch;
  }
}


CvTexMap cvglCV::preprocess(const cv::UMat &input_frame, ICVProcessor *proc,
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


void cvglCV::triggerAnalysis(std::chrono::time_point<std::chrono::system_clock> timestamp,
                             uint64_t generation, uint64_t epoch, double interval,
                             double aspect, ICVProcessor *proc)
{
    // Called only from submitFrame, inside m_submit_lock, so seq order is submit order.
    const uint64_t seq = ++m_frame_seq;

    if (proc) {
        // Check congestion BEFORE enqueueing analysis work
        // analyzeAsync will enqueue to m_thread_pool, so check queue size first
        // Allow up to 4 pending items (since we have 4 threads)
        if (m_shutting_down) return;

        if (m_thread_pool && m_thread_pool->queue_size() >= 4) {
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
        
        proc->analyzeAsync(
            timestamp,
            m_minsize,
            m_maxsize,
            m_parents_only,
            [this, proc, generation, epoch, interval, aspect, seq](AnalysisData data) {
                data.processor_generation = generation;
                data.track_epoch = epoch;
                data.frame_interval = interval;
                data.aspect = aspect;

                // 1. Fast path: Geometry for Visualization/GL
                // This runs on the calling thread (worker thread from analyzeAsync)
                if (m_shutting_down) return;
                if (m_geometry_callback) m_geometry_callback(data);

                // 2. Slow path: Tracking (ID assignment) + Mapping (Lua/OSC)
                // Re-enqueue so the current thread returns to the pool; m_tracking then runs
                // tracking and mapping one frame at a time, in submit order, skipping to the
                // newest analysis when several are ready.
                if (m_shutting_down) return;
                m_thread_pool->enqueue([this, proc, seq, d = std::move(data)]() mutable {
                    if (m_shutting_down) return;
                    m_tracking.offer(seq, TrackingItem{proc, std::move(d)});
                });
            }
        );
    } else {
        // Pass-through mode: Clear analysis data
        AnalysisData emptyData;
        emptyData.frame_time = timestamp;
        emptyData.processor_generation = generation;
        emptyData.track_epoch = epoch;
        emptyData.frame_interval = interval;
        emptyData.aspect = aspect;
        if (m_geometry_callback) m_geometry_callback(emptyData);
        m_tracking.offer(seq, TrackingItem{nullptr, std::move(emptyData)});
    }
}

void cvglCV::runTracking(TrackingItem &item)
{
    if (m_shutting_down) return;
    // m_tracked_epoch is touched only here; the gate runs one item at a time. The first tracked
    // frame of an epoch is tracked against empty history: all note-ons, no note-offs.
    if (item.proc && item.data.track_epoch != m_tracked_epoch) item.proc->resetTracking();
    if (item.proc) item.proc->analysisThread(item.data);
    m_tracked_epoch = item.data.track_epoch;
    if (m_mapping_callback) m_mapping_callback(std::move(item.data));
}


std::vector<Parameter> cvglCV::getParameters()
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
                ++m_track_epoch;
            }),
    };
}

void cvglCV::stop() {
    m_shutting_down = true;
}

bool cvglCV::submitFrame(cv::UMat processed_display_frame, int camera_id,
                         std::chrono::system_clock::time_point frame_timestamp, bool analyze)
{
  // Preprocess and Analyze (Protected by the submit lock)
  // using try_to_lock ensures we simply drop frames if the CV engine is busy,
  // rather than blocking the camera driver or causing race conditions.
  std::unique_lock<std::mutex> cv_lock(m_submit_lock, std::try_to_lock);
  if (!cv_lock.owns_lock())
    return false;

  // Generation, epoch and processor read together: see m_select_lock. The analysis runs on the
  // processor that preprocessed this frame even if /cv/use/preprocess lands in between.
  uint64_t generation, epoch;
  ICVProcessor *proc;
  {
    std::lock_guard<std::mutex> sl(m_select_lock);
    generation = m_processor_generation.load();
    epoch = m_track_epoch;
    proc = m_active_processor.load();
  }
  // Every accepted submit moves the interval, analysed or not: a flow value spans the gap since
  // the previous submitted frame.
  const double interval =
      m_prev_submit_time
          ? std::chrono::duration<double>(frame_timestamp - *m_prev_submit_time).count()
          : 0.0;
  m_prev_submit_time = frame_timestamp;
  const double aspect = processed_display_frame.rows > 0
                            ? (double)processed_display_frame.cols / processed_display_frame.rows
                            : 0.0;
  std::set<std::string> in_use;
  {
    std::lock_guard<std::mutex> wl(m_textures_in_use_lock);
    in_use = m_textures_in_use;
  }
  CvTexMap textures = cvglCV::preprocess(processed_display_frame, proc, in_use);

  // Update Back Buffer (Locked - fast)
  // We do this inside the CV lock to ensure the displayed frame matches analysis input
  if (!processed_display_frame.empty())
  {
    std::unique_lock<std::mutex> lock(m_frame_lock);
    m_frame_back = processed_display_frame;
    m_frame_back_time = frame_timestamp;
    m_frame_back_camera = camera_id;
    m_textures_back = CvTexSet{frame_timestamp, std::move(textures)};
  }

  signalFrameReady();

  if (analyze)
  {
    triggerAnalysis(frame_timestamp, generation, epoch, interval, aspect, proc);
  }
  return true;
}

void cvglCV::shutdownWorkers()
{
  // Nullify thread pools in processors so they don't use dangling pointers to the pool
  // while we are destroying it.
  for (auto &p : m_processors)
  {
    if (p)
      p->setThreadPools(nullptr, nullptr);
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

bool cvglCV::swapFrameBuffers()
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

std::chrono::system_clock::time_point cvglCV::displayFrameTime() const
{
  return m_frame_front_time;
}

int cvglCV::displayFrameCamera() const
{
  return m_frame_front_camera;
}

const cv::UMat &cvglCV::getDisplayFrame() const
{
  // The GL thread reads from the front buffer, which it now owns.
  return m_frame_front;
}

cv::UMat &cvglCV::getCaptureFrame()
{
  // The camera thread gets a reference to the back buffer to write into.
  return m_frame_back;
}

void cvglCV::signalFrameReady()
{
  // The camera thread calls this (lock-free) to signal it's done writing.
  m_frame_ready_to_swap = true;
}

void cvglCV::setTexturesInUse(std::set<std::string> in_use)
{
  std::lock_guard<std::mutex> lock(m_textures_in_use_lock);
  m_textures_in_use = std::move(in_use);
}

std::vector<std::string> cvglCV::texNames() const
{
  std::set<std::string> names{"mask"};
  for (const auto &p : m_processors)
    for (const auto &n : p->texNames())
      names.insert(n);
  return {names.begin(), names.end()};
}
