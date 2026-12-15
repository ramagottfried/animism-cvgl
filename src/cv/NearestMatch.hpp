#pragma once

#include <opencv2/core.hpp>
#include <vector>

// Matches this frame's positions to the last frame's: each previous position, in order, takes the
// nearest current one within `radius` (Euclidean, inclusive) that no earlier previous one took; on
// equal distance the later current index wins. ContourSet::track and InstanceIds use it.
struct NearestMatch
{
  std::vector<int> prev_to_cur; // per previous position: its current index, -1 = gone
  std::vector<int> cur_to_prev; // per current position: its previous index, -1 = new
};

NearestMatch matchNearest(const std::vector<cv::Point2f> &prev, const std::vector<cv::Point2f> &cur,
                          double radius);
