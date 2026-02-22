#pragma once
#include "cvglObjectBase.h"
#include <glm/glm.hpp>

struct LineVertex {
    glm::vec2 prev_pos;
    glm::vec2 current_pos;
    glm::vec2 next_pos;
    float side;
};

class cvglLineObject : public cvglObjectBase
{
public:
    void upload() override;
    void clear() override;

    void addVertices(const std::vector<LineVertex>& vertices);

    // --- Geometry Update Interface ---
    void update(const std::vector<std::vector<cv::Point2f>>& polygons, float half_w, float half_h, float resize_factor, bool closed) override;
    void update(const std::vector<cv::Mat>& polygons, float half_w, float half_h, float resize_factor, bool closed) override;
    void update(const std::vector<cv::RotatedRect>& rects, float half_w, float half_h, float resize_factor) override;
    void update(const std::vector<cv::Mat>& all_contours, const std::vector<std::vector<cv::Vec4i>>& defects, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor) override;
    void update(const std::vector<cv::Mat>& all_contours, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor, bool closed) override;


private:
    std::vector<LineVertex> m_vertices;
    bool m_is_dirty = true;
};
