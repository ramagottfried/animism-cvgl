#pragma once

#include "cvglObjectBase.h"
#include <vector>

// Forward declaration for the triangulator
namespace mapbox { namespace util { template <typename N> struct Earcut; } }

/**
 * @class cvglStandardObject
 * @brief A concrete mesh object for standard, triangulated geometry.
 *
 * This class manages a list of vertices and indices and can triangulate
 * polygon data. It inherits the OpenGL handle management from cvglObjectBase.
 */
class cvglStandardObject : public cvglObjectBase
{
public:
    // The vertex structure is now an implementation detail of this class.
    struct Vertex {
        glm::vec3 position;
        glm::vec2 texcoord;

        Vertex(const glm::vec3& pos = glm::vec3(0), const glm::vec2& tex = glm::vec2(0))
            : position(pos), texcoord(tex) {}
    };

    cvglStandardObject() = default;
    ~cvglStandardObject() override = default;

    // --- Core Data Management ---
    void upload() override;
    void clear() override;
    void addVertex(const Vertex& v);
    void addVertex(const glm::vec3& pos, const glm::vec2& tex);
    void triangulate(const std::vector<std::vector<glm::vec2>>& polygon, uint32_t index_offset);

    // --- Overridden Geometry Update Interface ---
    void update(const std::vector<std::vector<cv::Point2f>>& polygons, float half_w, float half_h, float resize_factor, bool closed) override;
    void update(const std::vector<cv::Mat>& polygons, float half_w, float half_h, float resize_factor, bool closed) override;
    void update(const std::vector<cv::RotatedRect>& rects, float half_w, float half_h, float resize_factor) override;
    void update(const std::vector<cv::Mat>& all_contours, const std::vector<std::vector<cv::Vec4i>>& defects, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor) override;
    void update(const std::vector<cv::Mat>& all_contours, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor, bool closed) override;
    void updateWithQuad(const cv::Rect2f& normalized_rect, const cv::Rect2f& tex_coords);

    // Helpers
    void addCircle(const glm::vec2& center, float rx, float ry, int segments = 32);
    void addQuadLine(const cv::Point2f& p1, const cv::Point2f& p2, float half_w, float half_h, float width);
protected:
    std::vector<Vertex> m_vertices;
    std::vector<uint32_t> m_indices;
};