#pragma once
#include <chrono>
#include <map>
#include <string>

#include <opencv2/core.hpp>

// Named images a CV processor publishes for GL. A tex is a processor's own name ("mask",
// "display"); the "cv_" prefix belongs to the GL side (`cv_<name>` = the active processor's).
using CvTexMap = std::map<std::string, cv::UMat>; // tex name (no "cv_") -> image

struct CvTexSet
{
  std::chrono::system_clock::time_point time{}; // the frame's; read by GL's new-set check
  CvTexMap textures;
};
