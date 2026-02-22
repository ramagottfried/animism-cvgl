#pragma once

#include "cvglAnalysisData.hpp"
#include "Drawable.hpp"
#include "IControllable.hpp"
#include <unordered_map>
#include <vector>
#include <string>

/**
 * @class cvglContourGeometryExtractor
 * @brief Single-pass geometry extractor for analysis contours, hulls, and defects.
 */
class cvglContourGeometryExtractor
{
public:
    cvglContourGeometryExtractor() = default;
    ~cvglContourGeometryExtractor() = default;

    // Build geometry for all enabled analysis features in a single pass.
    void build(const AnalysisData& data, std::unordered_map<std::string, Drawable>& drawables, float resize_factor, float line_width, float dot_radius, float min_depth);
};
