#ifdef WITH_CUDA
#include "opencv2/cudaarithm.hpp"
#include "opencv2/cudaoptflow.hpp"
#endif

// #include "opencv2/video/tracking.hpp" // Now in ProcessorDenseFlow

#include "cvglCV.hpp"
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

  // Initialize Processors. The key is what /use/preprocess selects by; order only sets the GUI list.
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
  std::vector<Parameter> params;
  params.push_back(
      {"/use/preprocess", "Select the CV processor by name, or \"none\" for passthrough.",
      [this](const auto &m) {
        std::string key = m.template get<std::string>();
        if (key == "none") {
          m_use_preprocess = -1;
          m_active_processor = nullptr;
          return;
        }
        for (size_t i = 0; i < m_processor_keys.size(); ++i) {
          if (m_processor_keys[i] == key) {
            m_use_preprocess = (int)i;
            m_active_processor = m_processors[i].get();
            return;
          }
        }
        std::string known = "none";
        for (const auto& k : m_processor_keys) known += ", " + k;
        std::cerr << "\033[1;31m[cvglCV] /use/preprocess: no processor \"" << key
                  << "\". Known: " << known << "\033[0m" << std::endl;
      },
      ::ParamType::STRING,
      nullptr,
      [this]() -> std::string {
        int i = m_use_preprocess.load();
        return i < 0 ? "none" : m_processor_keys[i];
      }
      });
  return params;
}


cv::UMat cvglCV::preprocess(const cv::UMat &input_frame)
{
    // 1. Resize input centrally
    float scale = m_resize.load();
    if (scale <= 0.0f) scale = 1.0f;
    
    cv::UMat resized_input;
    if (scale < 0.99f) { // Float epsilon safeish check
        cv::resize(input_frame, resized_input, cv::Size(), scale, scale, cv::INTER_AREA);
    } else {
        resized_input = input_frame;
    }

    // Need a local handle to ensure thread safety
    ICVProcessor* proc = m_active_processor;

    cv::UMat output;
    
    if (proc) {
        // Pass the ALREADY RESIZED image to the processor.
        proc->process(resized_input, output);

        // Update display output (what the user sees in Inspector / Mask)
        cacheMaskFrameForDraw(proc->getMaskFrame());
    } else {
        // Passthrough Mode (nullptr)
        // Just copy input to output and display it effectively as the mask
        if (!resized_input.empty()) {
            resized_input.copyTo(output);
            cacheMaskFrameForDraw(output);
        }
    }
    
    return output;
}


void cvglCV::triggerAnalysis(std::chrono::time_point<std::chrono::system_clock> timestamp)
{
    if (ICVProcessor* proc = getActiveProcessor()) {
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
            [this, proc](AnalysisData data) {
                // 1. Fast path: Geometry for Visualization/GL
                // This runs on the calling thread (worker thread from analyzeAsync)
                if (m_shutting_down) return;
                processGeometry(data);

                // 2. Slow path: Tracking (ID assignment) + Mapping (Lua/OSC)
                // Re-enqueue for tracking/mapping to allow the current thread to return to the pool
                // Use the processor's tracking logic
                if (m_shutting_down) return;
                m_thread_pool->enqueue([this, proc, d = std::move(data)]() mutable {
                    if (m_shutting_down) return;
                    proc->analysisThread(d); 
                    processMapping(d);
                });
            }
        );
    } else {
        // Pass-through mode: Clear analysis data
        AnalysisData emptyData;
        emptyData.frame_time = timestamp;
        processGeometry(emptyData);
        processMapping(emptyData);
    }
}


std::vector<Parameter> cvglCV::getParameters()
{
    std::vector<Parameter> params;
    
    // Tracking Parameters - now synchronized to processors
    params.push_back(Parameter("/track_radius", "Tracking search radius (normalized 0-1)",
        [this](const auto &m) { 
            float val = m.getFloat();
            m_track_radius = val; 
            // Propagate to all processors (or just active)
            for(auto& p : m_processors) p->setTrackRadius(val);
        },
        ::ParamType::FLOAT, 
        [this](){ return (float)m_track_radius; }, // Getter Float
        nullptr, // Getter Int
        0.0f, 1.0f));

    params.push_back(Parameter("/min_size", "Minimum contour size",
        [this](const auto &m) { m_minsize = m.getFloat(); },
        ::ParamType::FLOAT, 
        [this](){ return m_minsize.load(); }, // Getter Float
        nullptr, // Getter Int
        0.0f, 1.0f));

    params.push_back(Parameter("/max_size", "Maximum contour size",
        [this](const auto &m) { m_maxsize = m.getFloat(); },
        ::ParamType::FLOAT, 
        [this](){ return m_maxsize.load(); }, // Getter Float
        nullptr, // Getter Int
        0.0f, 1.0f));

    params.push_back(Parameter("/parents_only", "Only track parent contours",
        [this](const auto &m) { m_parents_only = (bool)m.getFloat(); },
        ::ParamType::BOOLEAN, 
        [this](){ return (float)m_parents_only.load(); }, // Getter Float (used for Bool)
        nullptr, // Getter Int
        0.0f, 1.0f));

    params.push_back(Parameter("/track/reset", "Reset tracking history and IDs.",
        [this](const auto &m) { 
            if (m.getInt() > 0) {
                 for(auto& p : m_processors) p->resetTracking();
            }
        },
        ::ParamType::TRIGGER, 
        [](){ return 0.0f; }, 
        nullptr, 
        0.0f, 1.0f));
        
    return params;
}

std::vector<Parameter> cvglCV::getAllProcessorParameters()
{
    std::vector<Parameter> params;
    // Base params
    std::vector<Parameter> base = getParameters();
    params.insert(params.end(), base.begin(), base.end());
    
    // Strategy params
    std::vector<Parameter> strat = getStrategyParams();
    params.insert(params.end(), strat.begin(), strat.end());

    // All Processor params
    for(const auto& proc : m_processors) {
        if(proc) {
            std::vector<Parameter> proc_params = proc->getParameters();
            params.insert(params.end(), proc_params.begin(), proc_params.end());
        }
    }
    return params;
}

void cvglCV::stop() {
    m_shutting_down = true;
}



void cvglCV::swapFrameBuffers()
{
  // This is called by the GL thread.
  // It acquires the lock and, if a new frame is ready, swaps the buffers.
  std::unique_lock<std::mutex> lock(m_frame_lock);
  if (m_frame_ready_to_swap.exchange(false))
  {
    std::swap(m_frame_front, m_frame_back);
  }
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

// --- Mask Frame Management ---
// Used for displaying the processor's output (e.g. threshold, flow) as a mask overlay

void cvglCV::getMaskFrame(cv::OutputArray out)
{
  std::lock_guard<std::mutex> lock(m_lock);
  if (!m_mask_frame.empty())
  {
    m_mask_frame.copyTo(out);
  }
}

void cvglCV::cacheMaskFrameForDraw(const cv::UMat &input)
{
  std::lock_guard<std::mutex> lock(m_lock);
  if (input.empty())
    return;

  // Convert to 3-channel BGR for consistent texture upload
  if (input.channels() == 1)
  {
    cv::cvtColor(input, m_mask_frame, cv::COLOR_GRAY2BGR);
  }
  else if (input.channels() == 3)
  {
    input.copyTo(m_mask_frame);
  }
  else if (input.channels() == 4)
  {
    cv::cvtColor(input, m_mask_frame, cv::COLOR_BGRA2BGR);
  }
}

void cvglCV::cacheMaskFrameForDraw(const cv::Mat &input)
{
  if (input.empty())
    return;
  cv::UMat umat;
  input.copyTo(umat);
  cacheMaskFrameForDraw(umat); // Calling the UMat overload which handles locking
}

