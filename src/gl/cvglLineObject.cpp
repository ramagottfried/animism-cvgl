#include "cvglLineObject.h"

void cvglLineObject::clear()
{
    m_vertices.clear();
    m_vertex_count = 0;
    m_is_dirty = true;
}

void cvglLineObject::addVertices(const std::vector<LineVertex>& vertices)
{
    if (vertices.empty()) return;

    // --- DEGENERATE TRIANGLE FIX ---
    // If the buffer already contains vertices from a previous shape,
    // we must insert a break in the triangle strip.
    if (!m_vertices.empty())
    {
        // 1. Add the last vertex of the PREVIOUS strip again.
        m_vertices.push_back(m_vertices.back());
        // 2. Add the first vertex of the NEW strip.
        m_vertices.push_back(vertices.front());
    }

    // Append the new vertices to the internal buffer.
    m_vertices.insert(m_vertices.end(), vertices.begin(), vertices.end());
    m_is_dirty = true;
}
 void cvglLineObject::update(const std::vector<std::vector<cv::Point2f>>& polygons, float half_w, float half_h, float resize_factor, bool closed)
 {
    // This method should only ADD geometry. The Scene is responsible for clearing
    // the object once per frame via the public clear() method.

     for (const auto& points : polygons)
     {
         if (points.size() < 2) continue;

         std::vector<LineVertex> generated_vertices;
         generated_vertices.reserve(points.size() * 2);

         for (size_t i = 0; i < points.size(); ++i)
         {
             const cv::Point2f& p_curr_cv = points[i];
             const cv::Point2f& p_prev_cv = (i > 0) ? points[i - 1] : p_curr_cv;
             const cv::Point2f& p_next_cv = (i < points.size() - 1) ? points[i + 1] : p_curr_cv;

             glm::vec2 p_prev( (p_prev_cv.x - half_w) / half_w, (half_h - p_prev_cv.y) / half_h );
             glm::vec2 p_curr( (p_curr_cv.x - half_w) / half_w, (half_h - p_curr_cv.y) / half_h );
             glm::vec2 p_next( (p_next_cv.x - half_w) / half_w, (half_h - p_next_cv.y) / half_h );

             generated_vertices.push_back({p_prev, p_curr, p_next, 1.0f});
             generated_vertices.push_back({p_prev, p_curr, p_next, -1.0f});
         }

         if (closed && points.size() > 1)
         {
             const auto& p_last_cv = points.back();
             const auto& p_first_cv = points.front();
             const auto& p_second_cv = points[1];

             glm::vec2 p_last( (p_last_cv.x - half_w) / half_w, (half_h - p_last_cv.y) / half_h );
             glm::vec2 p_first( (p_first_cv.x - half_w) / half_w, (half_h - p_first_cv.y) / half_h );
             glm::vec2 p_second( (p_second_cv.x - half_w) / half_w, (half_h - p_second_cv.y) / half_h );

             generated_vertices.push_back({p_last, p_first, p_second, 1.0f});
             generated_vertices.push_back({p_last, p_first, p_second, -1.0f});
         }
         addVertices(generated_vertices);
     }
 }

void cvglLineObject::update(const std::vector<cv::Mat>& polygons, float half_w, float half_h, float resize_factor, bool closed)
{
    // This method should only ADD geometry. The Scene is responsible for clearing
    // the object once per frame via the public clear() method.

     for (const auto& mat : polygons)
     {
         if (mat.empty() || mat.total() < 2) continue;

         std::vector<LineVertex> generated_vertices;
         size_t total = mat.total();
         generated_vertices.reserve(total * 2);

         int depth = mat.depth();
         const cv::Point* pts_i = (depth == CV_32S) ? mat.ptr<cv::Point>() : nullptr;
         const cv::Point2f* pts_f = (depth == CV_32F) ? mat.ptr<cv::Point2f>() : nullptr;

         auto getPoint = [&](size_t idx) -> cv::Point2f {
             if (pts_i) return (cv::Point2f)pts_i[idx];
             return pts_f[idx];
         };

         for (size_t i = 0; i < total; ++i)
         {
             const cv::Point2f p_curr_cv = getPoint(i);
             const cv::Point2f p_prev_cv = (i > 0) ? getPoint(i - 1) : p_curr_cv;
             const cv::Point2f p_next_cv = (i < total - 1) ? getPoint(i + 1) : p_curr_cv;

             glm::vec2 p_prev( (p_prev_cv.x - half_w) / half_w, (half_h - p_prev_cv.y) / half_h );
             glm::vec2 p_curr( (p_curr_cv.x - half_w) / half_w, (half_h - p_curr_cv.y) / half_h );
             glm::vec2 p_next( (p_next_cv.x - half_w) / half_w, (half_h - p_next_cv.y) / half_h );

             generated_vertices.push_back({p_prev, p_curr, p_next, 1.0f});
             generated_vertices.push_back({p_prev, p_curr, p_next, -1.0f});
         }

         if (closed && total > 1)
         {
             const auto p_last_cv = getPoint(total - 1);
             const auto p_first_cv = getPoint(0);
             const auto p_second_cv = getPoint(1);

             glm::vec2 p_last( (p_last_cv.x - half_w) / half_w, (half_h - p_last_cv.y) / half_h );
             glm::vec2 p_first( (p_first_cv.x - half_w) / half_w, (half_h - p_first_cv.y) / half_h );
             glm::vec2 p_second( (p_second_cv.x - half_w) / half_w, (half_h - p_second_cv.y) / half_h );

             generated_vertices.push_back({p_last, p_first, p_second, 1.0f});
             generated_vertices.push_back({p_last, p_first, p_second, -1.0f});
         }
         addVertices(generated_vertices);
     }
}

void cvglLineObject::update(const std::vector<cv::RotatedRect>& rects, float half_w, float half_h, float resize_factor)
{
    // This method should only ADD geometry. The Scene is responsible for clearing
    // the object once per frame via the public clear() method.

     for (const auto& rect : rects)
     {
         std::vector<LineVertex> generated_vertices;
         generated_vertices.reserve(8); // 4 points * 2 vertices each

         cv::Point2f pts[4];
         rect.points(pts);

         auto getPoint = [&](size_t idx) -> cv::Point2f {
             return pts[idx];
         };

         for (size_t i = 0; i < 4; ++i)
         {
             const cv::Point2f p_curr_cv = getPoint(i);
             const cv::Point2f p_prev_cv = (i > 0) ? getPoint(i - 1) : p_curr_cv;
             const cv::Point2f p_next_cv = (i < 3) ? getPoint(i + 1) : p_curr_cv;

             glm::vec2 p_prev( (p_prev_cv.x - half_w) / half_w, (half_h - p_prev_cv.y) / half_h );
             glm::vec2 p_curr( (p_curr_cv.x - half_w) / half_w, (half_h - p_curr_cv.y) / half_h );
             glm::vec2 p_next( (p_next_cv.x - half_w) / half_w, (half_h - p_next_cv.y) / half_h );

             generated_vertices.push_back({p_prev, p_curr, p_next, 1.0f});
             generated_vertices.push_back({p_prev, p_curr, p_next, -1.0f});
         }

         // Closed loop logic for rect
         {
             const auto p_last_cv = getPoint(3);
             const auto p_first_cv = getPoint(0);
             const auto p_second_cv = getPoint(1);

             glm::vec2 p_last( (p_last_cv.x - half_w) / half_w, (half_h - p_last_cv.y) / half_h );
             glm::vec2 p_first( (p_first_cv.x - half_w) / half_w, (half_h - p_first_cv.y) / half_h );
             glm::vec2 p_second( (p_second_cv.x - half_w) / half_w, (half_h - p_second_cv.y) / half_h );

             generated_vertices.push_back({p_last, p_first, p_second, 1.0f});
             generated_vertices.push_back({p_last, p_first, p_second, -1.0f});
         }
         addVertices(generated_vertices);
     }
}


void cvglLineObject::upload()
{
    if (!m_is_dirty || m_vertices.empty()) return;

    m_vertex_count = m_vertices.size();

    glBindVertexArray(m_VAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_VBO);
    glBufferData(GL_ARRAY_BUFFER, m_vertices.size() * sizeof(LineVertex), m_vertices.data(), GL_DYNAMIC_DRAW);

    // Describe the vertex layout for the line extrusion shader
    glEnableVertexAttribArray(0); // prev_pos
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)offsetof(LineVertex, prev_pos));

    glEnableVertexAttribArray(1); // current_pos
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)offsetof(LineVertex, current_pos));

    glEnableVertexAttribArray(2); // next_pos
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)offsetof(LineVertex, next_pos));

    glEnableVertexAttribArray(3); // side
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)offsetof(LineVertex, side));

    // Explicitly unbind any Element Buffer Object from this VAO's state.
    // This object uses glDrawArrays and must not have an EBO bound.
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    glBindVertexArray(0);
    m_is_dirty = false;
}
