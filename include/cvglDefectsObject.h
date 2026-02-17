#pragma once

#include "cvglStandardObject.h"

class cvglDefectsObject : public cvglStandardObject
{
public:
    cvglDefectsObject() = default;
    
    void update(const std::vector<cv::Mat>& all_contours, const std::vector<std::vector<cv::Vec4i>>& defects, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor) override;
    
    // Configuration
    bool show_lines = true;
    bool show_dots = true;
    float line_width = 1.0f; // in pixels
    float dot_radius = 2.0f; // in pixels
    float min_depth = 5.0f;

    // Use default/base implementations for others
    using cvglStandardObject::update;


private:
   void addQuadLine(const cv::Point2f& p1, const cv::Point2f& p2, float half_w, float half_h, float width);
   
   // IControllable
    std::vector<Parameter> getParameters() override;
};
