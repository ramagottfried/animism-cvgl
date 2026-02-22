#include "cvglStandardObject.h"
#include "cvglConversions.hpp"
#include "earcut.hpp"
#include <tuple>

cv::Point2f getBezierPoint(const std::vector<cv::Point2f>& points, float t);

 void cvglStandardObject::addVertex(const glm::vec3& pos, const glm::vec2& tex)
 { m_vertices.emplace_back(pos, tex); }

void cvglStandardObject::addVertex(const Vertex& v)
 {
     m_vertices.push_back(v);
 }

 void cvglStandardObject::clear()
 {
     m_vertices.clear();
     m_indices.clear();
 }

 void cvglStandardObject::upload()
 {
     m_vertex_count = m_vertices.size();
     m_index_count = m_indices.size();

     if (m_vertex_count == 0) return;

     glBindVertexArray(m_VAO);

     glBindBuffer(GL_ARRAY_BUFFER, m_VBO);
     glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(Vertex), m_vertices.data(), GL_DYNAMIC_DRAW);

     if (m_index_count > 0) {
         glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_EBO);
         glBufferData(GL_ELEMENT_ARRAY_BUFFER, m_indices.size() * sizeof(uint32_t), m_indices.data(), GL_DYNAMIC_DRAW);
     }

     glEnableVertexAttribArray(0);
     glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, position));
     glEnableVertexAttribArray(1);
     glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, texcoord));

     glDisableVertexAttribArray(2);
     glDisableVertexAttribArray(3);
 }

 void cvglStandardObject::triangulate(const std::vector<std::vector<glm::vec2>>& polygon, uint32_t index_offset)
 {
     if (polygon.empty() || polygon.back().size() < 3) {
         return;
     }
 
    // Convert the glm::vec2 polygon into the std::tuple format that earcut expects.
    std::vector<std::vector<std::tuple<double, double>>> polygon_for_earcut;
    for (const auto& shell : polygon) {
        std::vector<std::tuple<double, double>> converted_shell;
        converted_shell.reserve(shell.size());
        for (const auto& p : shell) {
            converted_shell.emplace_back(p.x, p.y);
        }
        polygon_for_earcut.push_back(std::move(converted_shell));
    }
 
     std::vector<uint32_t> local_indices = mapbox::earcut<uint32_t>(polygon_for_earcut);

     if (!local_indices.empty())
     {
         m_indices.reserve(m_indices.size() + local_indices.size());
         for (uint32_t local_index : local_indices)
         {
             m_indices.push_back(local_index + index_offset);
         }
     }
 }

void cvglStandardObject::update(const std::vector<std::vector<cv::Point2f>>& polygons, float half_w, float half_h, float resize_factor, bool closed)
 {
    // This method should only ADD geometry. The Scene is responsible for clearing
    // the object once per frame via the public clear() method.
    // clear();
     float frame_width = half_w * 2.f;
     float frame_height = half_h * 2.f;

     for (const auto& points : polygons) {
         if (points.size() < 3) continue;

         uint32_t index_offset = m_vertices.size();

         std::vector<std::vector<glm::vec2>> polygon_for_triangulation;
         std::vector<glm::vec2> shell;
         for(const auto& p : points) {
             float ndc_x = (p.x / frame_width) * 2.f - 1.f;
             float ndc_y = 1.f - (p.y / frame_height) * 2.f; // Invert Y
             addVertex({ndc_x, ndc_y, 0.0f}, {p.x / frame_width, p.y / frame_height});
             shell.push_back({ndc_x, ndc_y});
         }
         polygon_for_triangulation.push_back(shell);

         triangulate(polygon_for_triangulation, index_offset);
     }
 }

void cvglStandardObject::update(const std::vector<cv::Mat>& polygons, float half_w, float half_h, float resize_factor, bool closed)
{
    float frame_width = half_w * 2.f;
    float frame_height = half_h * 2.f;

    for (const auto& mat : polygons) {
        if (mat.empty() || mat.total() < 3) continue;

        uint32_t index_offset = m_vertices.size();

        std::vector<std::vector<glm::vec2>> polygon_for_triangulation;
        std::vector<glm::vec2> shell;
        shell.reserve(mat.total());

        int depth = mat.depth();
        if (depth == CV_32S) {
            const cv::Point* pts = mat.ptr<cv::Point>();
            size_t total = mat.total();
            for(size_t i=0; i<total; ++i) {
                float x = (float)pts[i].x;
                float y = (float)pts[i].y;
                float ndc_x = (x / frame_width) * 2.f - 1.f;
                float ndc_y = 1.f - (y / frame_height) * 2.f; 
                addVertex({ndc_x, ndc_y, 0.0f}, {x / frame_width, y / frame_height});
                shell.push_back({ndc_x, ndc_y});
            }
        } else if (depth == CV_32F) {
            const cv::Point2f* pts = mat.ptr<cv::Point2f>();
            size_t total = mat.total();
            for(size_t i=0; i<total; ++i) {
                float x = pts[i].x;
                float y = pts[i].y;
                float ndc_x = (x / frame_width) * 2.f - 1.f;
                float ndc_y = 1.f - (y / frame_height) * 2.f; 
                addVertex({ndc_x, ndc_y, 0.0f}, {x / frame_width, y / frame_height});
                shell.push_back({ndc_x, ndc_y});
            }
        }

        polygon_for_triangulation.push_back(shell);
        triangulate(polygon_for_triangulation, index_offset);
    }
}

void cvglStandardObject::update(const std::vector<cv::RotatedRect>& rects, float half_w, float half_h, float resize_factor)
{
    float frame_width = half_w * 2.f;
    float frame_height = half_h * 2.f;

    for (const auto& rect : rects) {
        cv::Point2f pts[4];
        rect.points(pts);

        uint32_t index_offset = m_vertices.size();


        for (int i = 0; i < 4; ++i) {
             glm::vec2 ndc = cvgl::toNDC(pts[i], half_w, half_h); 
             addVertex({ndc.x, ndc.y, 0.0f}, {pts[i].x / frame_width, pts[i].y / frame_height});
        }
        
        // Manual quad triangulation (0-1-2, 0-2-3)
        // Vertices are added in order 0,1,2,3
        m_indices.push_back(index_offset + 0);
        m_indices.push_back(index_offset + 1);
        m_indices.push_back(index_offset + 2);

        m_indices.push_back(index_offset + 0);
        m_indices.push_back(index_offset + 2);
        m_indices.push_back(index_offset + 3);
    }
}

void cvglStandardObject::update(const std::vector<cv::Mat>& all_contours, const std::vector<std::vector<cv::Vec4i>>& defects, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor)
{
// No-op or reserved for future use. Defects are now handled by specialized objects like cvglDotsObject.
}


void cvglStandardObject::updateWithQuad(const cv::Rect2f& normalized_rect, const cv::Rect2f& tex_coords)
{
    clear();
    float x = normalized_rect.x;
    float y = normalized_rect.y;
    float w = normalized_rect.width;
    float h = normalized_rect.height;

    addVertex({x,     y,     0.0f}, {tex_coords.x, tex_coords.y});
    addVertex({x + w, y,     0.0f}, {tex_coords.x + tex_coords.width, tex_coords.y});
    addVertex({x,     y + h, 0.0f}, {tex_coords.x, tex_coords.y + tex_coords.height});
    addVertex({x + w, y + h, 0.0f}, {tex_coords.x + tex_coords.width, tex_coords.y + tex_coords.height});

    m_indices = {0, 1, 2, 1, 3, 2}; // Standard quad indices
}

// Precompute unit circle for optimization
static const int CIRCLE_SEGMENTS = 24;
static std::vector<glm::vec2> unit_circle;

void cvglStandardObject::addCircle(const glm::vec2& center, float rx, float ry, int segments)
{
    // Lazy initialization of lookup table
    // (Note: this is not thread-safe if multiple objects are created/updated in parallel threads,
    // but here updates happen on the main thread sequentially).
    if (unit_circle.empty()) {
        for (int i = 0; i <= CIRCLE_SEGMENTS; ++i) {
            float angle = (float)i / (float)CIRCLE_SEGMENTS * 2.f * 3.14159f;
            unit_circle.push_back({cos(angle), sin(angle)});
        }
    }

    uint32_t center_idx = m_vertices.size();
    addVertex({center.x, center.y, 0.f}, {0.5f, 0.5f});

    const auto& circle_pts = unit_circle;
    // Fallback if segments requested don't match our precomputed table
    if (segments != CIRCLE_SEGMENTS) {
        for (int i = 0; i <= segments; ++i) {
            float angle = (float)i / (float)segments * 2.f * 3.14159f;
            float x = center.x + cos(angle) * rx;
            float y = center.y + sin(angle) * ry;
            
            uint32_t current_idx = m_vertices.size();
            addVertex({x, y, 0.f}, {0.5f + 0.5f * cos(angle), 0.5f + 0.5f * sin(angle)});
            
            if (i > 0) {
                m_indices.push_back(center_idx);
                m_indices.push_back(current_idx - 1);
                m_indices.push_back(current_idx);
            }
        }
    } else {
        // Optimized path
        for (size_t i = 0; i < circle_pts.size(); ++i) {
            float x = center.x + circle_pts[i].x * rx;
            float y = center.y + circle_pts[i].y * ry;
            
            uint32_t current_idx = m_vertices.size();
            // UVs are also precomputable: 0.5 + 0.5 * cos/sin
            addVertex({x, y, 0.f}, {0.5f + 0.5f * circle_pts[i].x, 0.5f + 0.5f * circle_pts[i].y});
            
            if (i > 0) {
                m_indices.push_back(center_idx);
                m_indices.push_back(current_idx - 1);
                m_indices.push_back(current_idx);
            }
        }
    }
}

void cvglStandardObject::update(const std::vector<cv::Mat>& all_contours, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor, bool closed)
{
    float frame_width = half_w * 2.f;
    float frame_height = half_h * 2.f;

    for (int idx : contour_idx) {
        if (idx < 0 || idx >= (int)all_contours.size()) continue;
        const auto& mat = all_contours[idx];
        
        if (mat.empty() || mat.total() < 3) continue;

        uint32_t index_offset = m_vertices.size();

        std::vector<std::vector<glm::vec2>> polygon_for_triangulation;
        std::vector<glm::vec2> shell;
        shell.reserve(mat.total());

        int depth = mat.depth();
        if (depth == CV_32S) {
            const cv::Point* pts = mat.ptr<cv::Point>();
            size_t total = mat.total();
            for(size_t i=0; i<total; ++i) {
                float x = (float)pts[i].x;
                float y = (float)pts[i].y;
                float ndc_x = (x / frame_width) * 2.f - 1.f;
                float ndc_y = 1.f - (y / frame_height) * 2.f; 
                addVertex({ndc_x, ndc_y, 0.0f}, {x / frame_width, y / frame_height});
                shell.push_back({ndc_x, ndc_y});
            }
        } else if (depth == CV_32F) {
            const cv::Point2f* pts = mat.ptr<cv::Point2f>();
             size_t total = mat.total();
            for(size_t i=0; i<total; ++i) {
                float x = pts[i].x;
                float y = pts[i].y;
                float ndc_x = (x / frame_width) * 2.f - 1.f;
                float ndc_y = 1.f - (y / frame_height) * 2.f; 
                addVertex({ndc_x, ndc_y, 0.0f}, {x / frame_width, y / frame_height});
                shell.push_back({ndc_x, ndc_y});
            }
        }

        polygon_for_triangulation.push_back(shell);
        triangulate(polygon_for_triangulation, index_offset);
    }
}

void cvglStandardObject::addQuadLine(const cv::Point2f& p1, const cv::Point2f& p2, float half_w, float half_h, float width)
{
    // Convert to NDC
    glm::vec2 v1((p1.x / (half_w * 2.f)) * 2.f - 1.f, 1.f - (p1.y / (half_h * 2.f)) * 2.f);
    glm::vec2 v2((p2.x / (half_w * 2.f)) * 2.f - 1.f, 1.f - (p2.y / (half_h * 2.f)) * 2.f);

    glm::vec2 dir = v2 - v1;
    float len = glm::length(dir);
    if (len < 0.0001f) return;

    dir /= len;
    glm::vec2 normal(-dir.y, dir.x);

    // w_ndc_x and w_ndc_y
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
