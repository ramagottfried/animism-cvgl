#pragma once

#include "osc/MapOSC.hpp"
#include <opencv2/core.hpp>
#include <glm/glm.hpp>


namespace cvgl
{

    // Helper: Convert OpenCV point (0..width, 0..height) to OpenGL NDC (-1..1, -1..1)
    // Vertical coordinate is flipped (CV y=0 is top, GL y=1 is top).
    inline glm::vec2 toNDC(const cv::Point2f& p, const float half_w, const float half_h) {
        return glm::vec2((p.x - half_w) / half_w, (half_h - p.y) / half_h);
    }

    std::vector<float> getRGBA( OSCAtomVector& msg );
}
