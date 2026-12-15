#include "cv/NearestMatch.hpp"

NearestMatch matchNearest(const std::vector<cv::Point2f> &prev, const std::vector<cv::Point2f> &cur,
                          double radius)
{
  NearestMatch m;
  m.prev_to_cur.assign(prev.size(), -1);
  m.cur_to_prev.assign(cur.size(), -1);
  for (size_t j = 0; j < prev.size(); j++)
  {
    double min_dist = radius;
    int closest_idx = -1;
    for (size_t i = 0; i < cur.size(); i++)
    {
      const double delta = cv::norm(cur[i] - prev[j]);
      if (delta <= radius && m.cur_to_prev[i] == -1)
      {
        if (min_dist >= delta)
        {
          min_dist = delta;
          closest_idx = (int)i;
        }
      }
    }
    if (closest_idx > -1)
    {
      m.prev_to_cur[j] = closest_idx;
      m.cur_to_prev[closest_idx] = (int)j;
    }
  }
  return m;
}
