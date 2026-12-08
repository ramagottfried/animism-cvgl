#pragma once

#include <opencv2/core.hpp>
#include <Eigen/Dense>
#include <chrono>
#include <map>
#include <string>
#include <unordered_map>

#include "io/MapOSC.hpp"

struct PixStats
{
  double min = std::numeric_limits<double>::max();
  double max = 0;
  double mean = 0;
  double sum = 0;
  double dev_sum = 0;
  double variance = 0;
  long count = 0;
};

// convert everything to eigen here?

struct AnalysisData
{

  double halfW, halfH;

  size_t ncontours = 0;
  std::vector<cv::Mat> contours;

  std::vector<int> contour_idx;
  std::vector<cv::Vec4i> hierarchy;
  std::vector<cv::Mat> hullP_vec;
  std::vector<cv::Mat> hullI_vec;

  std::vector<std::vector<cv::Vec4i>> defects_vec;
  std::vector<cv::RotatedRect> minRect_vec;

  // vector 1: contour id
  // vector 2: stats for each input channel
  // note: focus(i) is derived from the "edge_strength" and "intensity" layers (appendFocusLayers)
  std::vector<std::vector<PixStats>> pix_channel_stats;
  std::vector<std::string> layer_names; // Names of the analysis layers (e.g. "red", "flow_x")

  std::vector<cv::Point2f> centroids;

  // data used for mapping:
  // Eigen::ArrayXi          id;
  Eigen::ArrayXi parent; // (idx)

  Eigen::ArrayXd contour_area;
  Eigen::ArrayXd hull_area;
  Eigen::ArrayXi hull_count;

  Eigen::ArrayXd center_x;
  Eigen::ArrayXd center_y;
  Eigen::ArrayXd centroid_x;
  Eigen::ArrayXd centroid_y;

  Eigen::ArrayXd size_x;
  Eigen::ArrayXd size_y;
  Eigen::ArrayXd parimeter;
  Eigen::ArrayXd angle;
  Eigen::ArrayXd eccentricity;
  Eigen::ArrayXd rotrect_minor;
  Eigen::ArrayXd rotrect_major;
  Eigen::ArrayXd focus;

  Eigen::ArrayXd defect_dist_sum;
  Eigen::ArrayXi defect_count;
  Eigen::ArrayXi convex;

  Eigen::ArrayXd elongation;
  Eigen::ArrayXd verticality;
  Eigen::ArrayXd centroid_dist;  // from center
  Eigen::ArrayXd centroid_angle; // from center

  // Shape metrics (blob-first analysis)
  Eigen::ArrayXd fill_ratio;    // maskPixels / contourArea (1.0 = solid)
  Eigen::ArrayXd solidity;      // contourArea / hullArea (1.0 = convex)
  Eigen::ArrayXd extent;        // contourArea / bboxArea

  // maybe useful someday, but leaving out for now
  // Eigen::ArrayXd          defect_rel_x; // rel from centroid
  // Eigen::ArrayXd          defect_rel_y;
  // Eigen::ArrayXd          defect_rel_angle;

  Eigen::ArrayXd defect_rel_depthweight;
  Eigen::ArrayXd defect_rel_mean_angle;

  Eigen::ArrayXd elapsed_contour;
  Eigen::ArrayXd start_centroid_x;
  Eigen::ArrayXd start_centroid_y;

  Eigen::ArrayXd delta_centroid_x;
  Eigen::ArrayXd delta_centroid_y;
  Eigen::ArrayXd delta_centroid_dist;

  // idx refers to list order in arrays
  std::vector<int32_t> noteOn_idx;
  std::vector<int32_t> sustain_idx;
  std::vector<int32_t> noteOff_prev_idx;

  std::vector<int> id;                 // idx -> id lookup
  std::unordered_map<int, int> id_idx; // id -> idx lookup
  std::vector<int> prev_id;            // store for prev frame ids

  std::vector<std::chrono::time_point<std::chrono::system_clock>> start_time;

  std::chrono::time_point<std::chrono::system_clock> frame_time;

  // Seconds from the previous frame CVPipeline::processFrame accepted (any camera, analysed or
  // not) to this one, measured between their frame_time stamps; 0 on the first. It is the span a
  // consecutive-frame value covers (DenseFlow's flow, Difference). <= 0 means no usable interval
  // (the first frame, or a system_clock step backward).
  double frame_interval = 0;

  // Width over height of the accepted frame: the scene centroid_x/centroid_y are fractions of
  // (processors resample, never crop). Stamped on passthrough frames too. 0 = no frame yet.
  double aspect = 0;

  // CVPipeline's processor change count (processorChangeCount()) when this frame was preprocessed;
  // 0 = never stamped. A value other than the current count means a processor that is no longer
  // selected made it.
  uint64_t n_processor_changes = 0;

  // CVPipeline's tracking-restart count when the frame was accepted; bumped by a real processor
  // change and by /cv/track/reset; 0 = never stamped. Not exposed to Lua.
  uint64_t n_tracking_restarts = 0;

  void initSizeFromIdx()
  {
    size_t n = contour_idx.size();
    ncontours = n;

    // --- Resize all std::vector members ---
    id_idx.reserve(n); // Reserve is fine here as it's populated with emplace
    start_time.resize(n);
    pix_channel_stats.resize(n);
    centroids.resize(n); // This was missing and is critical for the parallel thread

    // --- Resize all Eigen::Array members ---
    // This ensures every array has the correct size before any thread
    // attempts to write to it.
    parent.resize(n);
    contour_area.resize(n); contour_area.setZero();
    hull_area.resize(n);    hull_area.setZero();
    hull_count.resize(n);   hull_count.setZero();
    center_x.resize(n);     center_x.setZero();
    center_y.resize(n);     center_y.setZero();
    centroid_x.resize(n);   centroid_x.setZero();
    centroid_y.resize(n);   centroid_y.setZero();
    size_x.resize(n);       size_x.setZero();
    size_y.resize(n);       size_y.setZero();
    parimeter.resize(n);    parimeter.setZero();
    angle.resize(n);        angle.setZero();
    eccentricity.resize(n); eccentricity.setZero();
    rotrect_minor.resize(n); rotrect_minor.setZero();
    rotrect_major.resize(n); rotrect_major.setZero();
    focus.resize(n);        focus.setZero();
    defect_dist_sum.resize(n); defect_dist_sum.setZero();
    defect_count.resize(n);    defect_count.setZero();
    convex.resize(n);          convex.setZero();
    elongation.resize(n);      elongation.setZero();
    verticality.resize(n);     verticality.setZero();
    centroid_dist.resize(n);   centroid_dist.setZero();
    centroid_angle.resize(n);  centroid_angle.setZero();
    defect_rel_depthweight.resize(n); defect_rel_depthweight.setZero();
    defect_rel_mean_angle.resize(n);  defect_rel_mean_angle.setZero();
    fill_ratio.resize(n);      fill_ratio.setZero();
    solidity.resize(n);        solidity.setZero();
    extent.resize(n);          extent.setZero();

    // --- FIX: Explicitly resize all tracking-related arrays ---
    // Previously, these were initialized via assignment, which is less robust.
    // Explicitly resizing them here makes the initialization strategy uniform
    // and guarantees they are correctly sized.
    delta_centroid_x.resize(n);     delta_centroid_x.setZero();
    delta_centroid_y.resize(n);     delta_centroid_y.setZero();
    delta_centroid_dist.resize(n);  delta_centroid_dist.setZero();
    start_centroid_x.resize(n);     start_centroid_x.setZero();
    start_centroid_y.resize(n);     start_centroid_y.setZero();
    elapsed_contour.resize(n);      elapsed_contour.setZero();

    // --- Clear containers that are built during the tracking stage ---
    // These don't need resizing, but should be cleared to ensure a clean state.
    id.clear();
    noteOn_idx.clear();
    sustain_idx.clear();
    noteOff_prev_idx.clear();
  }

  MapOSC getOSC() const;
};

/**
 * @struct AnalysisResults
 * @brief A container for geometry data processed from a CV analysis pass,
 * ready to be consumed by the Scene.
 */
struct AnalysisResults
{
  AnalysisData data;
};

// Named images a CV processor publishes for GL. A tex is a processor's own name ("mask",
// "display"); the "cv_" prefix belongs to the GL side (`cv_<name>` = the active processor's).
using CvTexMap = std::map<std::string, cv::UMat>; // tex name (no "cv_") -> image

struct CvTexSet
{
  std::chrono::system_clock::time_point time{}; // the frame's; read by GL's new-set check
  CvTexMap textures;
};