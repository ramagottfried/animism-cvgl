#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

// We remove background_segm.hpp as it's now internal to ProcessorDifference
// #include "opencv2/video/background_segm.hpp" 

#include "cv/AnalysisData.hpp"
#include "utils/ThreadPool.hpp"
#include "cv/NewestAnalysisGate.hpp"
#include "params/IControllable.hpp"

#include "cv/CvTexSet.hpp"
#include "cv/processors/ICVProcessor.hpp"

class CVPipeline : public IControllable
{

public:
  CVPipeline(); // Defined in cpp

  // Preprocess: runs `proc` on the frame and returns the `in_use` textures it published (names
  // without "cv_"). `proc` is reset when it differs from the last one run (null included). `proc`
  // nullptr is passthrough: publishes nothing.
  CvTexMap preprocess(const cv::UMat &input_frame, ICVProcessor *proc,
                      const std::set<std::string> &in_use);

  // Frame Buffer Management
  // Returns true when a new camera frame was swapped in.
  bool swapFrameBuffers();
  const cv::UMat &analysisFrame() const;
  // When the analysis frame was captured (GL thread only, like analysisFrame).
  std::chrono::system_clock::time_point analysisFrameTime() const;
  // The camera id the analysis frame came from (GL thread only); -1 before the first frame.
  int analysisFrameCamera() const;

  // The textures published with the analysis frame (GL thread only, the front set like the front
  // frame).
  const CvTexSet &displayTextures() const
  {
    return m_textures_front;
  }
  // Names of the textures GL wants (no "cv_"); read by the camera thread in processFrame.
  void setTexturesInUse(std::set<std::string> in_use);
  // Every tex name any processor may publish: "mask" plus each texNames(), sorted, unique, no
  // "cv_".
  std::vector<std::string> texNames() const;

  // Allow GUI to inspect active processor
  ICVProcessor* getActiveProcessor() const { return m_active_processor.load(); }

  // Counts real processor changes (/cv/use/preprocess), from 1. Analysis results carry the value in
  // force when their frame was preprocessed, so geometry from a deselected processor can be told
  // apart from the current one's (AnalysisData::n_processor_changes).
  uint64_t processorChangeCount() const { return m_n_processor_changes.load(); }

  // True when the processor has changed since `data` was made, and for data never stamped (0).
  bool processorChanged(const AnalysisData &data) const
  {
    return data.n_processor_changes != m_n_processor_changes.load();
  }

  // Names /cv/use/preprocess accepts, in m_processors order; "none" (passthrough) is not listed.
  const std::vector<std::string>& getProcessorKeys() const { return m_processor_keys; }

  // Every processor, active or not (their parameters are all registered at startup).
  const std::vector<std::unique_ptr<ICVProcessor>>& getProcessors() const { return m_processors; }

  // Preprocesses `frame` (from camera `camera_id`), stores it as the next analysis frame and, if
  // `analyze`, queues analysis.
  // Returns false without doing anything when the previous frame is still in preprocess: only one
  // frame is taken at a time and the others are dropped, never queued.
  bool processFrame(cv::UMat frame, int camera_id, std::chrono::system_clock::time_point timestamp,
                   bool analyze);

  // Stops and joins the analysis threads. Call after the cameras have stopped and before anything
  // the result callbacks touch is destroyed.
  void shutdownWorkers();

  std::atomic<float> &resizeFactor() { return m_resize; }



  // Called on an analysis thread with each frame's result, before tracking. For display.
  void setGeometryCallback(std::function<void(AnalysisData &)> callback)
  {
    m_geometry_callback = std::move(callback);
  }

  // Called on an analysis thread after tracking, one frame at a time in frame order (newest wins).
  // For Lua and OSC.
  void setMappingCallback(std::function<void(AnalysisData)> callback)
  {
    m_mapping_callback = std::move(callback);
  }

  virtual void stop();


  // setters
  std::vector<Parameter> getParameters() override;
  std::vector<Parameter> getStrategyParams();

  inline size_t imageSize()
  {
    // This will now be based on the back buffer, which is correct for analysis purposes.
    return m_frame_back.rows * m_frame_back.cols;
  }

protected:
  // The facts stamped onto a frame's result, read when the frame is accepted.
  struct FrameStamp
  {
    std::chrono::system_clock::time_point frame_time;
    uint64_t n_processor_changes = 0;
    uint64_t n_tracking_restarts = 0;
    double frame_interval = 0;
    double aspect = 0;
  };

  // Frames queued for an analysis thread before a new one is dropped: one per thread.
  static constexpr size_t kMaxQueuedFrames = 4;

  // Called only by processFrame, under m_process_lock. Drops the frame when shutting down or when
  // kMaxQueuedFrames frames are already queued; otherwise takes the processor's analysisInput() and
  // queues one pool task for the frame (passthrough, proc nullptr, makes an empty result).
  void analyzeFrame(const FrameStamp &stamp, ICVProcessor *proc);

  // On the thread that made the result: the geometry callback (for display), then the tracking
  // gate.
  void processResult(uint64_t seq, ICVProcessor *proc, AnalysisData data);

  // Processor Integration
  // We hold all available strategies. (Moved up for safe destruction order: ThreadPool dies first)
  std::vector<std::unique_ptr<ICVProcessor>> m_processors;
  std::vector<std::string> m_processor_keys; // parallel to m_processors
  // Written by /cv/use/preprocess on whichever thread sets it; read by the camera thread and the
  // GUI.
  std::atomic<ICVProcessor*> m_active_processor{nullptr};
  // Processor change count: bumped by a real processor change (selectProcessor).
  std::atomic<uint64_t> m_n_processor_changes{1};
  // Makes (m_n_processor_changes, m_n_tracking_restarts, m_active_processor) change and be read
  // together. With three separate atomics no load order makes the triple consistent: a frame
  // stamped with an old tracking restart count but a new processor change count (or the reverse)
  // would let a cue see one frame tracked against stale history. Under this lock a frame's
  // processor change count, tracking restart count and processor always belong together, so a new
  // processor change count implies a new tracking restart count and the new processor. The
  // atomics stay atomic because the GUI and CueRunner read them lock-free. Lock order:
  // m_process_lock -> m_select_lock; nothing takes m_process_lock while holding this.
  std::mutex m_select_lock;
  // Tracking restart count: bumped by a real processor change and by /cv/track/reset. Guarded by
  // m_select_lock. A frame tracked after a restart starts from empty history (runTracking).
  uint64_t m_n_tracking_restarts = 1;
  void selectProcessor(int index, ICVProcessor* proc);

  // One analysis awaiting tracking and the cue's frame tick; `proc` is null in passthrough.
  struct TrackingItem
  {
    ICVProcessor *proc;
    AnalysisData data;
  };
  // Analyses finish in any order; this runs tracking + the mapping callback one at a time, in
  // frame order, newest wins. Declared before m_thread_pool so it outlives the pool's threads.
  void runTracking(TrackingItem &item);
  NewestAnalysisGate<TrackingItem> m_tracking{[this](TrackingItem &item) { runTracking(item); }};
  // The tracking restart count of the last item runTracking ran (passthrough included); touched
  // only in runTracking, which the gate runs one item at a time.
  uint64_t m_n_tracking_restarts_applied = 0;
  std::atomic<uint64_t> m_frame_seq{0}; // stamped in analyzeFrame, under m_process_lock

  std::unique_ptr<ThreadPool> m_thread_pool;
  std::unique_ptr<ThreadPool> m_contour_thread_pool; // Dedicated pool for per-contour work

  std::mutex m_frame_lock;
  std::atomic<bool> m_frame_ready_to_swap{false};


  std::atomic<float> m_resize{1}; 

  // Object tracking params
  std::atomic<float> m_minsize{0.00};
  std::atomic<float> m_maxsize{0.59};
  std::atomic<bool> m_parents_only{0};
  double m_track_radius = 0.2;

  // Mode Selection
  int m_color_mode = 2; 
  std::atomic<int> m_use_preprocess{0}; // index into m_processors, -1 = "none" (passthrough)

  std::atomic<bool> m_shutting_down{false};

private:
  // The camera thread calls this (lock-free) to signal it is done writing the back buffer.
  void signalFrameReady();
  static void stampResult(AnalysisData &data, const FrameStamp &s);

  cv::UMat m_frame_back, m_frame_front;
  // Capture times of the two frame buffers; they swap with the frames, under m_frame_lock.
  std::chrono::system_clock::time_point m_frame_back_time, m_frame_front_time;
  // The camera id of the two frame buffers; they swap with the frames, under m_frame_lock.
  int m_frame_back_camera = -1, m_frame_front_camera = -1;
  // Textures made with the two frame buffers; they swap with the frames, under m_frame_lock.
  CvTexSet m_textures_back, m_textures_front;
  std::set<std::string> m_textures_in_use;
  std::mutex m_textures_in_use_lock;
  ICVProcessor *m_last_proc = nullptr; // only under m_process_lock
  std::optional<std::chrono::system_clock::time_point> m_prev_frame_time; // only under m_process_lock
  // src_color_sized, sob removed (handled by Processor internally)

  std::function<void(AnalysisData &)> m_geometry_callback;
  std::function<void(AnalysisData)> m_mapping_callback;
  std::mutex m_process_lock;
};
