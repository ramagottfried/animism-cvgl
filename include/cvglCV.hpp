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

#include "cvglAnalysisData.hpp"
#include "cvglTheadPool.hpp"
#include "NewestAnalysisGate.hpp"
#include "IControllable.hpp"

#include "cv/CvTexSet.hpp"
#include "cv/processors/ICVProcessor.hpp"

class cvglCV : public IControllable
{

public:
  cvglCV(); // Defined in cpp

  // Preprocess: runs `proc` on the frame and returns the `in_use` textures it published (names
  // without "cv_"). `proc` is reset when it differs from the last one run (null included). `proc`
  // nullptr is passthrough: publishes nothing.
  CvTexMap preprocess(const cv::UMat &input_frame, ICVProcessor *proc,
                      const std::set<std::string> &in_use);

  // Update: accept timestamp to track frame origin time
  // void analyzeContour(cv::UMat threshold_img, std::chrono::time_point<std::chrono::system_clock> timestamp); // Deprecated
  
  // `generation` and `epoch` are stamped on the result as AnalysisData::processor_generation and
  // track_epoch. `proc` is the processor that preprocessed the frame (nullptr: passthrough, empty
  // result).
  void triggerAnalysis(std::chrono::time_point<std::chrono::system_clock> timestamp,
                       uint64_t generation, uint64_t epoch, double interval, double aspect,
                       ICVProcessor *proc);

  // Frame Buffer Management
  // Returns true when a new camera frame was swapped in.
  bool swapFrameBuffers();
  const cv::UMat &getDisplayFrame() const;
  // When the display frame was captured (GL thread only, like getDisplayFrame).
  std::chrono::system_clock::time_point displayFrameTime() const;
  // The camera id the display frame came from (GL thread only); -1 before the first frame.
  int displayFrameCamera() const;
  cv::UMat &getCaptureFrame();
  void signalFrameReady();

  // The textures published with the display frame (GL thread only, the front set like the front
  // frame).
  const CvTexSet &displayTextures() const
  {
    return m_textures_front;
  }
  // Names of the textures GL wants (no "cv_"); read by the camera thread in submitFrame.
  void setTexturesInUse(std::set<std::string> in_use);
  // Every tex name any processor may publish: "mask" plus each texNames(), sorted, unique, no
  // "cv_".
  std::vector<std::string> texNames() const;

  // Allow GUI to inspect active processor
  ICVProcessor* getActiveProcessor() const { return m_active_processor.load(); }

  // Counts real processor changes (/cv/use/preprocess), from 1. Analysis results carry the value in
  // force when their frame was preprocessed, so geometry from a deselected processor can be told
  // apart from the current one's (AnalysisData::processor_generation).
  uint64_t processorGeneration() const { return m_processor_generation.load(); }

  // Names /cv/use/preprocess accepts, in m_processors order; "none" (passthrough) is not listed.
  const std::vector<std::string>& getProcessorKeys() const { return m_processor_keys; }

  // Every processor, active or not (their parameters are all registered at startup).
  const std::vector<std::unique_ptr<ICVProcessor>>& getProcessors() const { return m_processors; }

  // Preprocesses `frame` (from camera `camera_id`), stores it as the next display frame and, if
  // `analyze`, queues analysis.
  // Returns false without doing anything when the previous frame is still in preprocess: only one
  // frame is taken at a time and the others are dropped, never queued.
  bool submitFrame(cv::UMat frame, int camera_id, std::chrono::system_clock::time_point timestamp,
                   bool analyze);

  // Stops and joins the analysis threads. Call after the cameras have stopped and before anything
  // the result callbacks touch is destroyed.
  void shutdownWorkers();

  std::atomic<float> &resizeFactor() { return m_resize; }



  /**
      called from worker thread, when m_data has been set
   */

  // Called on an analysis thread with each frame's contour geometry. Fast path, for display.
  void setGeometryCallback(std::function<void(AnalysisData &)> callback)
  {
    m_geometry_callback = std::move(callback);
  }

  // Called on an analysis thread after tracking, with the same frame's data. For Lua and OSC.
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
  // Centralized pipeline logic is now inlined in triggerAnalysis

  // Processor Integration
  // We hold all available strategies. (Moved up for safe destruction order: ThreadPool dies first)
  std::vector<std::unique_ptr<ICVProcessor>> m_processors;
  std::vector<std::string> m_processor_keys; // parallel to m_processors
  // Written by /cv/use/preprocess on whichever thread sets it; read by the camera thread and the
  // GUI.
  std::atomic<ICVProcessor*> m_active_processor{nullptr};
  // Bumped by a real processor change (selectProcessor).
  std::atomic<uint64_t> m_processor_generation{1};
  // Makes (m_processor_generation, m_track_epoch, m_active_processor) change and be read together.
  // With three separate atomics no load order makes the triple consistent: a frame stamped with an
  // old epoch but a new generation (or the reverse) would let a cue see one frame tracked against
  // stale history. Under this lock a frame's generation, epoch and processor always belong
  // together, so a new generation implies a new epoch and the new processor. The atomics stay
  // atomic because the GUI and CueRunner read them lock-free. Lock order: m_submit_lock ->
  // m_select_lock; nothing takes m_submit_lock while holding this.
  std::mutex m_select_lock;
  // Tracking epoch: bumped by a real processor change and by /cv/track/reset. Guarded by
  // m_select_lock. A frame tracked in a new epoch starts from empty history (runTracking).
  uint64_t m_track_epoch = 1;
  void selectProcessor(int index, ICVProcessor* proc);

  // One analysis awaiting tracking and the cue's frame tick; `proc` is null in passthrough.
  struct TrackingItem
  {
    ICVProcessor *proc;
    AnalysisData data;
  };
  // Analyses finish in any order; this runs tracking + the mapping callback one at a time, in
  // submit order, newest wins. Declared before m_thread_pool so it outlives the pool's threads.
  void runTracking(TrackingItem &item);
  NewestAnalysisGate<TrackingItem> m_tracking{[this](TrackingItem &item) { runTracking(item); }};
  // The epoch of the last item runTracking ran (passthrough included); touched only in
  // runTracking, which the gate runs one item at a time.
  uint64_t m_tracked_epoch = 0;
  std::atomic<uint64_t> m_frame_seq{0}; // stamped in triggerAnalysis, under m_submit_lock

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
  cv::UMat m_frame_back, m_frame_front;
  // Capture times of the two display buffers; they swap with the frames, under m_frame_lock.
  std::chrono::system_clock::time_point m_frame_back_time, m_frame_front_time;
  // The camera id of the two display buffers; they swap with the frames, under m_frame_lock.
  int m_frame_back_camera = -1, m_frame_front_camera = -1;
  // Textures made with the two display buffers; they swap with the frames, under m_frame_lock.
  CvTexSet m_textures_back, m_textures_front;
  std::set<std::string> m_textures_in_use;
  std::mutex m_textures_in_use_lock;
  ICVProcessor *m_last_proc = nullptr; // only under m_submit_lock
  std::optional<std::chrono::system_clock::time_point> m_prev_submit_time; // only under m_submit_lock
  // src_color_sized, sob removed (handled by Processor internally)

  std::function<void(AnalysisData &)> m_geometry_callback;
  std::function<void(AnalysisData)> m_mapping_callback;
  std::mutex m_submit_lock;
};
