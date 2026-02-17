#include "cvglDefectsObject.h"
#include <glm/glm.hpp>

void cvglDefectsObject::update(const std::vector<cv::Mat>& all_contours, const std::vector<std::vector<cv::Vec4i>>& defects, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor)
{
    clear(); // Clear existing geometry

    // Zero-copy defect rendering: Extract points directly from contours based on defect indices
    if (defects.size() != contour_idx.size()) return; // sanity check

    for (size_t i = 0; i < contour_idx.size(); ++i) {
        int c_id = contour_idx[i];
        if (c_id < 0 || c_id >= all_contours.size()) continue;

        const cv::Mat& contour = all_contours[c_id];
        if (contour.empty()) continue;

        const auto& d_vec = defects[i];
        if (d_vec.empty()) continue;

        const cv::Point* pts = (const cv::Point*)contour.data; // Assuming CV_32S
        int npts = (int)contour.total();

        // Estimate memory needs to prevent reallocations
        // Each defect could add 1 circle (26 verts, 72 indices) + 2 lines (8 verts, 12 indices)
        // Adjust based on show_dots/show_lines
        size_t est_verts = m_vertices.size() + d_vec.size() * (26 + 8);
        size_t est_inds = m_indices.size() + d_vec.size() * (72 + 12);
        if (m_vertices.capacity() < est_verts) m_vertices.reserve(est_verts);
        if (m_indices.capacity() < est_inds) m_indices.reserve(est_inds);

        for (const auto& d : d_vec) {
            // d[3] is the defect depth in fixed-point format (scaled by 256).
            // Dividing by 256 converts it to pixel units.
            float depth = (float)d[3] / 256.f; 
            
            // Filter using member parameter (min_depth)
            if (depth < min_depth) continue;

            int start_idx = d[0];
            int end_idx = d[1];
            int far_idx = d[2];

            if (far_idx < npts) {
                 cv::Point p_far = pts[far_idx];
                 // Points are already in the analysis coordinate space (matching half_w/half_h).
                 // We do NOT need to scale them.

                 if (show_dots) {
                    // Adjust pixel radius for the resized coordinate space
                    float effective_radius = dot_radius * resize_factor;
                    float rx_ndc = effective_radius / half_w; 
                    float ry_ndc = effective_radius / half_h;
                    
                    glm::vec2 v_far( (p_far.x / (half_w * 2.f)) * 2.f - 1.f, 1.f - (p_far.y / (half_h * 2.f)) * 2.f );
                    addCircle(v_far, rx_ndc, ry_ndc, 24); 
                 }

                 if (show_lines && start_idx < npts && end_idx < npts) {
                    cv::Point p_start = pts[start_idx];
                    cv::Point p_end = pts[end_idx];
                    
                    // Adjust line width for the resized coordinate space
                    float effective_width = line_width * resize_factor;
                    
                    addQuadLine(p_start, p_far, half_w, half_h, effective_width);
                    addQuadLine(p_far, p_end, half_w, half_h, effective_width);
                 }
            }
        }
    }
}

void cvglDefectsObject::addQuadLine(const cv::Point2f& p1, const cv::Point2f& p2, float half_w, float half_h, float width)
{
    // Convert to NDC
    glm::vec2 v1((p1.x / (half_w * 2.f)) * 2.f - 1.f, 1.f - (p1.y / (half_h * 2.f)) * 2.f);
    glm::vec2 v2((p2.x / (half_w * 2.f)) * 2.f - 1.f, 1.f - (p2.y / (half_h * 2.f)) * 2.f);

    glm::vec2 dir = v2 - v1;
    float len = glm::length(dir);
    if (len < 0.0001f) return;

    dir /= len;
    glm::vec2 normal(-dir.y, dir.x);

    // Width in NDC. Width is in pixels.
    // X scale: 2.0 / width_pixels.  Y scale: 2.0 / height_pixels.
    // But normal is normalized direction.
    // We want offset in X and Y such that total width is 'width' pixels.
    // half_width_ndc_x = (width/2) / (half_w * 2) * 2 = width / (2 * half_w)
    float w_ndc_x = width / (2.0f * half_w);
    float w_ndc_y = width / (2.0f * half_h);

    glm::vec2 offset(normal.x * w_ndc_x, normal.y * w_ndc_y);

    uint32_t idx = m_vertices.size();
    
    // Quad vertices
    addVertex({v1.x - offset.x, v1.y - offset.y, 0.f}, {0,0});
    addVertex({v1.x + offset.x, v1.y + offset.y, 0.f}, {1,0});
    addVertex({v2.x + offset.x, v2.y + offset.y, 0.f}, {1,1});
    addVertex({v2.x - offset.x, v2.y - offset.y, 0.f}, {0,1});

    // Two triangles
    m_indices.push_back(idx);
    m_indices.push_back(idx + 1);
    m_indices.push_back(idx + 2);

    m_indices.push_back(idx);
    m_indices.push_back(idx + 2);
    m_indices.push_back(idx + 3);
}

std::vector<Parameter> cvglDefectsObject::getParameters()
{
    std::vector<Parameter> params;

    params.push_back({"defects/show_lines", "Show lines for defects.", 
        [this](const auto &v) { this->show_lines = v.getInt() > 0; },
        ParamType::BOOLEAN, [this]() { return this->show_lines ? 1.f : 0.f; }, nullptr, 0.f, 1.f});
    
    params.push_back({"defects/show_dots", "Show dots for defects.", 
        [this](const auto &v) { this->show_dots = v.getInt() > 0; },
        ParamType::BOOLEAN, [this]() { return this->show_dots ? 1.f : 0.f; }, nullptr, 0.f, 1.f});

    params.push_back({"defects/line_width", "Line width for defects (pixels).", 
        [this](const auto &v) { this->line_width = v.getFloat(); },
        ParamType::FLOAT, [this]() { return this->line_width; }, nullptr, 0.f, 10.f});

    params.push_back({"defects/dot_radius", "Dot radius for defects (pixels).", 
        [this](const auto &v) { this->dot_radius = v.getFloat(); },
        ParamType::FLOAT, [this]() { return this->dot_radius; }, nullptr, 0.f, 20.f});

    params.push_back({"defects/min_depth", "Minimum depth threshold for defects.", 
        [this](const auto &v) { this->min_depth = v.getFloat(); },
        ParamType::FLOAT, [this]() { return this->min_depth; }, nullptr, 0.f, 20.f});

    return params;
}
