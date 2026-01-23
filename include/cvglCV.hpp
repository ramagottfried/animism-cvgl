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
#include <opencv2/video/background_segm.hpp>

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

class cvglCV : public IControllable
{

public:
  cvglCV() : m_id_used(m_maxIDs)
  {
    cv::ocl::setUseOpenCL(true);

    m_thread_pool = std::make_unique<ThreadPool>(4); // Frame-level parallelism
    m_contour_thread_pool =
        std::make_unique<ThreadPool>(8); // Contour-level parallelism (separate to avoid deadlock)
    printf("cv optimization %i\n", cv::useOptimized());
  }

  cv::UMat preprocess(const cv::UMat &input_frame);

  // Update: accept timestamp to track frame origin time
  void analyzeContour(cv::UMat threshold_img,
                      std::chrono::time_point<std::chrono::system_clock> timestamp);

  // NEW: Update all helpers to accept the input frame.
  void preprocessBasic(const cv::UMat &input_frame);
  void preprocessDifference(const cv::UMat &input_frame);
  void preprocessCanny(const cv::UMat &input_frame);
  void preprocessDenseFlow(const cv::UMat &input_frame);

  std::vector<cv::UMat> colorSegmentation(const std::string &type = "kmeans");

  void getFlow();

  void analysisThread(AnalysisData &data);
  void analysisTracking(AnalysisData &data, const AnalysisData &prev_data);

  /**
      called from worker thread, when m_data has been set
   */
  virtual void processMapping(AnalysisData data)
  {
  }
  virtual void processGeometry(AnalysisData &data)
  {
  }

  std::vector<PixStats> getStatsChar(const cv::Mat &src, const cv::Mat &sobel, const cv::Mat &mask,
                                     const cv::Rect &roi);
  std::vector<PixStats> getStatsFloat(const cv::Mat &src, const cv::Mat &sobel, const cv::Mat &mask,
                                      const cv::Rect &roi);

  void swapFrameBuffers();
  const cv::UMat &getDisplayFrame() const;
  // Thread-safe access to display output
  // Returns a copy (or ref-counted handle) to avoid race conditions during release()
  void getDisplayOutput(cv::OutputArray out);

  // Helper to set display_output with automatic format conversion
  void setDisplayOutput(const cv::UMat &input);
  void setDisplayOutput(const cv::Mat &input);
  cv::UMat &getCaptureFrame();
  void signalFrameReady();

  // setters
  std::vector<Parameter> getParameters() override;

  inline void gaussSigma(int k)
  {
    m_gauss_sigma = k;
    m_gauss_ksize = m_gauss_sigma * 5;
  }

  inline void erosionSize(int er)
  {
    m_er_element =
        getStructuringElement(cv::MORPH_RECT, cv::Size(2 * er + 1, 2 * er + 1), cv::Point(er, er));
  }

  inline void diationSize(int di)
  {
    m_di_element =
        getStructuringElement(cv::MORPH_RECT, cv::Size(2 * di + 1, 2 * di + 1), cv::Point(di, di));
  }

  inline void cannyMin(float min)
  {
    m_canny_min = min;
  }

  inline void cannyMax(float max)
  {
    m_canny_max = max;
  }

  inline size_t imageSize()
  {
    // This will now be based on the back buffer, which is correct for analysis purposes.
    return m_frame_back.rows * m_frame_back.cols;
  }

protected:
  std::unique_ptr<ThreadPool> m_thread_pool;
  std::unique_ptr<ThreadPool> m_contour_thread_pool; // Dedicated pool for per-contour work

  std::mutex m_lock;

  // --- Double-buffering members for the video frame ---
  std::mutex m_frame_lock;
  cv::UMat m_frame_front; // For the GL thread to read from
  cv::UMat m_frame_back;  // For the Camera thread to write to
  std::atomic<bool> m_frame_ready_to_swap = {false};

  AnalysisData m_prev_data;

  cv::UMat m_prev_frame;
  cv::UMat src_color_sized, threshold_output, src_gray, src_blur_gray, sob, flow;
  cv::UMat display_output; // Dedicated output for GL visualization (separate from analysis)



  std::atomic<float> m_resize{1}; // { (512. / 1920), (512. / 1080.) };

  std::atomic<bool> m_invert{false};
  std::atomic<double> m_thresh{102};
  std::atomic<float> m_minsize{0.00};
  std::atomic<float> m_maxsize{0.59};
  std::atomic<bool> m_parents_only{0};
  double m_track_radius = 0.2;

  int m_color_mode = 2; // Not frequently changed? Or should be atomic too?
  std::atomic<int> m_use_preprocess{0};
  std::atomic<bool> m_reset_preprocess{false};

  std::atomic<float> m_canny_min{0};
  std::atomic<float> m_canny_max{30};

  std::atomic<int> m_gauss_sigma{5};
  std::atomic<int> m_gauss_ksize{25};
  cv::Mat m_er_element = cv::getStructuringElement(cv::MORPH_RECT, cv::Size(1, 1), cv::Point(0, 0));
  cv::Mat m_di_element = getStructuringElement(cv::MORPH_RECT, cv::Size(1, 1), cv::Point(0, 0));

  std::vector<cv::Point2f> m_track_points, m_next_track_points;

  size_t m_prev_n_flow_points = 0;
  cv::Ptr<cv::BackgroundSubtractorMOG2> pBackSub = cv::createBackgroundSubtractorMOG2();
  cv::Mat fgMask;

  cv::Ptr<cv::DenseOpticalFlow> dense_flow = cv::FarnebackOpticalFlow::create();

  const size_t m_maxIDs = 2048;

  std::vector<int> m_id_used;

private:
};
