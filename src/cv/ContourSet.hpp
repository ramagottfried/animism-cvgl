#pragma once

#include <atomic>
#include <vector>

#include <opencv2/core.hpp>

#include "cv/AnalysisData.hpp"
#include "params/IControllable.hpp"
#include "utils/ThreadPool.hpp"

// The contours of one image: finds them, measures them, and tracks them from frame to frame.
// CVPipeline has one, for the first running processor.
//
// Threads: analyzeContours and measureStats run on several analysis threads at once, a frame each.
// measureShapes and track run one frame at a time, in frame order (CVPipeline's NewestGate).
class ContourSet : public IControllable
{
public:
  // `contour_pool` runs measureShapes' per-contour work; it must outlive the set.
  explicit ContourSet(ThreadPool &contour_pool);

  // findContours on `threshold` (a binary image), keeping the contours inside the size and
  // parents_only settings, with their hulls and defects. Empty data for an empty image.
  AnalysisData analyzeContours(const cv::UMat &threshold) const;

  // Per-contour stats of each layer over the contour's filled area, whatever lies inside it
  // included, into data.pix_channel_stats and data.layer_names. A layer skips the pixels its own mask excludes (its stats are 0 where none
  // count). A layer that breaks StatLayer's rules prints an error and leaves the frame with no
  // pixel stats.
  static void measureStats(AnalysisData &data, const std::vector<StatLayer> &layers);

  // Each contour's shape: focus, areas, solidity, extent, rotated rect, moments, centroids, defect
  // stats. Reads the "edge_strength" and "intensity" stats for focus.
  void measureShapes(AnalysisData &data);

  // Matches this frame's contours to the last tracked frame's (ids, note-on / sustain / note-off
  // lists, deltas, start times), then keeps this frame as the history. Reads measureShapes'
  // centroids. A frame whose n_tracking_restarts differs from the history's starts from empty
  // history.
  void track(AnalysisData &data);

  // /cv/track_radius, /cv/min_size, /cv/max_size, /cv/parents_only
  std::vector<Parameter> getParameters() override;

private:
  static constexpr size_t kMaxIds = 2048;

  ThreadPool &m_contour_pool;

  // Tracking history: the last frame tracked, and which ids are taken.
  AnalysisData m_prev_data;
  std::vector<int> m_id_used;

  std::atomic<float> m_min_size{0.00f};
  std::atomic<float> m_max_size{0.59f};
  std::atomic<float> m_track_radius{0.2f};
  std::atomic<bool> m_parents_only{false};
};
