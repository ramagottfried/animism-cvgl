#pragma once

#include "gl/Drawable.hpp"
#include "cv/AnalysisData.hpp"
#include <string>
#include <unordered_map>

// How convexity defects are drawn. Sizes are in pixels of the analysed image.
struct DefectStyle
{
  float line_width = 1.0f;
  float dot_radius = 3.0f;
  float min_depth = 5.0f; // defects shallower than this are not drawn
};

/**
 * @class ContourGeometryExtractor
 * @brief Fills the meshes of the analysis drawables (contours, hulls, min rects, defects) from
 * one frame's AnalysisData, in a single pass over the contours. A disabled drawable is skipped.
 */
class ContourGeometryExtractor
{
public:
  void build(const AnalysisData &data, std::unordered_map<std::string, Drawable> &drawables,
             float resize_factor, const DefectStyle &defects);
};
