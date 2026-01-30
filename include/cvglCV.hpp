#pragma once
#include <iostream>
#include <atomic>
#include <thread>
#include <vector>

#include "opencv2/core/utility.hpp"
#include "opencv2/highgui.hpp"
#include "opencv2/imgcodecs.hpp"
#include "opencv2/imgproc.hpp"
#include "opencv2/video/tracking.hpp"
#include <opencv2/core/ocl.hpp>

// We remove background_segm.hpp as it's now internal to ProcessorDifference
// #include "opencv2/video/background_segm.hpp" 

#include "cvglConversions.hpp"
#include "cvglConvexHull.hpp"
#include "cvglObject.hpp"
#include "cvglAnalysisData.hpp"
#include "cvglTheadPool.hpp"
#include "MapOSC.hpp"
/*
 to do: don't send OSC bundle for mapping, send struct with analysis data like in fabrica
        go through the CV path and clean up a bit
        consider which parts should be part of the class (data-wise) and which parts should be more
 stateless
 */
#include "IControllable.hpp"

#include "cv/processors/ICVProcessor.hpp"

class cvglCV : public IControllable
{

public:
  cvglCV(); // Defined in cpp

  cv::UMat m_frame_back, m_frame_front;
  cv::UMat m_mask_frame;
  // src_color_sized, sob removed (handled by Processor internally)

  // Mutex for swapping/accessing buffers
  mutable std::mutex m_lock;
  // Preprocess: Returns {Analysis Threshold, Display Image}
  std::pair<cv::UMat, cv::UMat> preprocess(const cv::UMat &input_frame);

  // Update: accept timestamp to track frame origin time
  void analyzeContour(cv::UMat threshold_img,
                      std::chrono::time_point<std::chrono::system_clock> timestamp);

  // Frame Buffer Management
  void swapFrameBuffers();
  const cv::UMat &getDisplayFrame() const;
  cv::UMat &getCaptureFrame();
  void signalFrameReady();

  // Mask Frame Access (Used for Mask Texture)
  void setMaskFrame(const cv::UMat &input);
  void setMaskFrame(const cv::Mat &input);
  void getMaskFrame(cv::OutputArray out);

  // Allow GUI to inspect active processor
  ICVProcessor* getActiveProcessor() const { return m_active_processor; }


  void analysisThread(AnalysisData &data);
  void analysisTracking(AnalysisData &data, const AnalysisData &prev_data);

  /**
      called from worker thread, when m_data has been set
   */

  // overridden in MainProcess where the data is used for Lua and OSC
  virtual void processMapping(AnalysisData data){}

  // overridden in MainProcess where the GL objects are located
  virtual void processGeometry(AnalysisData &data){}

  // getStats methods removed (replaced by ICVProcessor::getPixStats)

  // setters
  std::vector<Parameter> getParameters() override;
  std::vector<Parameter> getStrategyParams();

  inline size_t imageSize()
  {
    // This will now be based on the back buffer, which is correct for analysis purposes.
    return m_frame_back.rows * m_frame_back.cols;
  }

protected:
  std::unique_ptr<ThreadPool> m_thread_pool;
  std::unique_ptr<ThreadPool> m_contour_thread_pool; // Dedicated pool for per-contour work

  std::mutex m_frame_lock;
  std::atomic<bool> m_frame_ready_to_swap{false};


  AnalysisData m_prev_data;

  // Processor Integration
  // We hold all available strategies.
  std::vector<std::unique_ptr<ICVProcessor>> m_processors;
  ICVProcessor* m_active_processor = nullptr;

  // Buffers
  // display_output IS needed as the final result for GL.

  std::atomic<float> m_resize{1}; 

  // Object tracking params
  std::atomic<float> m_minsize{0.00};
  std::atomic<float> m_maxsize{0.59};
  std::atomic<bool> m_parents_only{0};
  double m_track_radius = 0.2;

  // Mode Selection
  int m_color_mode = 2; 
  std::atomic<int> m_use_preprocess{0};
  std::atomic<bool> m_reset_preprocess{false};

  const size_t m_maxIDs = 2048;
  std::vector<int> m_id_used;

private:
};
