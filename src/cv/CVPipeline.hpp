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

#include "cv/AnalysisData.hpp"
#include "cv/ContourSet.hpp"
#include "utils/ThreadPool.hpp"
#include "utils/NewestGate.hpp"
#include "params/IControllable.hpp"

#include "cv/models/PointsModel.hpp"
#include "cv/processors/ICVProcessor.hpp"

class CVPipeline : public IControllable
{

public:
  // model_folders: the folders of paths.models, in priority order. Every model description found
  // there is loaded now and offered by name in /cv/process. None (the tests' `CVPipeline eng;`)
  // = no described models.
  explicit CVPipeline(const std::vector<std::string> &model_folders = {});

  // Preprocess: runs `running` on the frame, one after another in list order, and returns the
  // `in_use` textures the first one published (names without "cv_"); the others publish nothing.
  // A processor not in the last call's list is reset. An empty list is passthrough: publishes
  // nothing.
  CvTexMap preprocess(const cv::UMat &input_frame, const std::vector<ICVProcessor *> &running,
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

  // True while /cv/process lists this processor.
  bool isRunning(const ICVProcessor *proc) const;
  // The running processors' names, as /cv/process takes them ("basic denseflow", "none").
  std::string processNames() const;

  // Counts real processor changes (a different first processor in /cv/process), from 1. Analysis
  // results carry the value in force when their frame was preprocessed, so geometry from a
  // deselected processor can be told apart from the current one's
  // (AnalysisData::n_processor_changes).
  uint64_t processorChangeCount() const { return m_n_processor_changes.load(); }

  // True when the processor has changed since `data` was made, and for data never stamped (0).
  bool processorChanged(const AnalysisData &data) const
  {
    return data.n_processor_changes != m_n_processor_changes.load();
  }

  // Names /cv/process accepts, in m_processors order; "none" (passthrough) is not listed.
  const std::vector<std::string>& getProcessorKeys() const { return m_processor_keys; }

  // The points models (decoder.kind "movenet"), in /cv/models order; set once at construction.
  const std::vector<std::unique_ptr<PointsModel>> &getPointsModels() const { return m_points_models; }

  // The selected points models' names, as /cv/models takes them ("none" when none).
  std::string modelNames() const;

  // Every processor, running or not (their parameters are all registered at startup).
  const std::vector<std::unique_ptr<ICVProcessor>>& getProcessors() const { return m_processors; }

  // Preprocesses `frame` (from camera `camera_id`), stores it as the next analysis frame and, if
  // `analyze`, queues analysis.
  // Returns false without doing anything when the previous frame is still in preprocess: only one
  // frame is taken at a time and the others are dropped, never queued.
  bool processFrame(cv::UMat frame, int camera_id, std::chrono::system_clock::time_point timestamp,
                   bool analyze);

  // Stops and joins the analysis threads; frames still queued run to the end first. Call after the
  // cameras have stopped and before anything the result callbacks touch is destroyed.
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


  std::vector<Parameter> getParameters() override;
  std::vector<Parameter> getStrategyParams();

  inline size_t imageSize()
  {
    // Of the back buffer, which is what analysis reads.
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
  // kMaxQueuedFrames frames are already queued; otherwise takes each running processor's
  // analysisInput() and queues one pool task for the frame (passthrough, an empty list, makes an
  // empty result).
  void analyzeFrame(const FrameStamp &stamp, const std::vector<ICVProcessor *> &running);

  // On the thread that made the result: the geometry callback (for display), then the tracking
  // gate.
  void processResult(uint64_t seq, AnalysisData data);

  // Processor Integration
  // Every available strategy.
  std::vector<std::unique_ptr<ICVProcessor>> m_processors;
  std::vector<std::string> m_processor_keys; // parallel to m_processors
  // The described models of a points kind, made once in the constructor. Declared before
  // m_thread_pool, whose tasks call latest(): the pool is joined first.
  std::vector<std::unique_ptr<PointsModel>> m_points_models;
  // Processor change count: bumped by a real processor change (selectProcessors).
  std::atomic<uint64_t> m_n_processor_changes{1};
  // Makes (m_n_processor_changes, m_n_tracking_restarts, m_running) change and be read together,
  // so a frame's processor change count, tracking restart count and processors always belong
  // together. The atomics stay atomic because the GUI and CueRunner read them lock-free.
  // Lock order: m_process_lock -> m_select_lock; nothing takes m_process_lock while holding this.
  mutable std::mutex m_select_lock;
  // The processors that run on each frame, in order; the first finds the contours. Empty =
  // passthrough. Guarded by m_select_lock.
  std::vector<ICVProcessor *> m_running;
  // Tracking restart count: bumped by a real processor change and by /cv/track/reset. Guarded by
  // m_select_lock. A frame tracked after a restart starts from empty history (ContourSet::track).
  uint64_t m_n_tracking_restarts = 1;
  // /cv/process: parses the names, refuses a list that cannot run (red line, the running ones
  // stay), then selectProcessors.
  void setProcess(const std::string &names);
  void selectProcessors(std::vector<ICVProcessor *> running);
  // /cv/models: parses the names like setProcess, refuses what is not a points model (red line,
  // nothing changes), then selects them. Lock order: m_select_lock -> a model's lock.
  void setModels(const std::string &names);
  // Every processor's layers, in list order; of two with one name, the first.
  static std::vector<StatLayer> statLayers(const std::vector<ICVProcessor::AnalysisInput> &inputs,
                                           int color_mode);

  // Per-contour work (ContourSet::measureShapes).
  ThreadPool m_contour_thread_pool{8};
  // The first running processor's contours: finds, measures and tracks them. Its parameters are
  // /cv/*.
  ContourSet m_contours{m_contour_thread_pool};

  // Analyses finish in any order; this runs tracking + the mapping callback one at a time, in
  // frame order, newest wins.
  void runTracking(AnalysisData &data);
  NewestGate<AnalysisData> m_tracking{[this](AnalysisData &data) { runTracking(data); }};
  std::atomic<uint64_t> m_frame_seq{0}; // stamped in analyzeFrame, under m_process_lock

  std::mutex m_frame_lock;
  std::atomic<bool> m_frame_ready_to_swap{false};


  std::atomic<float> m_resize{1}; 
  // Color space of the contours' pixel stats (ICVProcessor::colorLayers); read on an analysis
  // thread.
  std::atomic<int> m_color_mode{2}; // Lab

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
  std::vector<ICVProcessor *> m_last_running; // only under m_process_lock
  std::optional<std::chrono::system_clock::time_point> m_prev_frame_time; // only under m_process_lock
  // src_color_sized, sob removed (handled by Processor internally)

  std::function<void(AnalysisData &)> m_geometry_callback;
  std::function<void(AnalysisData)> m_mapping_callback;
  std::mutex m_process_lock;

  // Frame-level parallelism. The last member, so its threads are joined before anything they use
  // is destroyed.
  std::unique_ptr<ThreadPool> m_thread_pool;
};
