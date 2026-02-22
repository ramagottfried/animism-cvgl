#include "cvglLineObject.h"
#include "cvglConversions.hpp"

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

     if (polygons.empty()) return;

     // 1. Calculate total vertices needed to reserve memory once
     size_t total_verts_needed = 0;
     size_t existing_count = m_vertices.size();
     
     // Count valid polygons and estimate vertex count
     size_t valid_polys = 0;
     for (const auto& mat : polygons) {
         if (mat.empty() || mat.total() < 2) continue;
         valid_polys++;
         total_verts_needed += mat.total() * 2; // 2 vertices per point
         if (closed) total_verts_needed += 2; // For closing segment (last-first-second)
     }

     // Degenerate triangles for breaks
     if (valid_polys > 0) {
         if (existing_count > 0) total_verts_needed += 2; // Connection from previous geometry to first polygon
         if (valid_polys > 1) total_verts_needed += (valid_polys - 1) * 2; // Connections between polygons
     }

     m_vertices.reserve(existing_count + total_verts_needed);

     bool first_polygon_processed = false;
     std::vector<glm::vec2> ndc_points;
     ndc_points.reserve(2000); // Heuristic reserve

     for (const auto& mat : polygons)
     {
         if (mat.empty() || mat.total() < 2) continue;

         size_t total = mat.total();
         int depth = mat.depth();
         const cv::Point* pts_i = (depth == CV_32S) ? mat.ptr<cv::Point>() : nullptr;
         const cv::Point2f* pts_f = (depth == CV_32F) ? mat.ptr<cv::Point2f>() : nullptr;

         // --- Cache NDC Points ---
         ndc_points.resize(total); 
         
         // Split loop to avoid per-pixel branching
         if (pts_i) {
             for (size_t i = 0; i < total; ++i) {
                 ndc_points[i] = cvgl::toNDC((cv::Point2f)pts_i[i], half_w, half_h);
             }
         } else if (pts_f) {
             for (size_t i = 0; i < total; ++i) {
                 ndc_points[i] = cvgl::toNDC(pts_f[i], half_w, half_h);
             }
         } else {
            // Should not happen for valid contours, but safe fallback
            continue; 
         }

         // --- Degenerate Triangle Link ---
         // If this is not the first polygon being added AND there's existing geometry
         // OR if this is a subsequent polygon after the first one in this batch.
         if (!m_vertices.empty() || first_polygon_processed) {
             // 1. Add the last vertex of the PREVIOUS strip again.
             m_vertices.push_back(m_vertices.back());
             
             // 2. Add the first vertex of the NEW strip.
             // This corresponds to the first point of the current polygon (i=0)
             // For i=0, p_prev = p_curr (if not total>1, handled by logic), p_next = p[1]
             glm::vec2 p0_curr = ndc_points[0];
             glm::vec2 p0_next = (total > 1) ? ndc_points[1] : p0_curr;
             
             // The first vertex of the new strip uses p_curr as p_prev for the degenerate point
             m_vertices.push_back({p0_curr, p0_curr, p0_next, 1.0f});
         }
         first_polygon_processed = true;

         for (size_t i = 0; i < total; ++i)
         {
             const glm::vec2& p_curr = ndc_points[i];
             const glm::vec2& p_prev = (i > 0) ? ndc_points[i - 1] : p_curr;
             const glm::vec2& p_next = (i < total - 1) ? ndc_points[i + 1] : p_curr;

             m_vertices.push_back({p_prev, p_curr, p_next, 1.0f});
             m_vertices.push_back({p_prev, p_curr, p_next, -1.0f});
         }

         if (closed && total > 1)
         {
             // These points are for the closing segment (last -> first)
             const glm::vec2& p_last = ndc_points[total - 1];
             const glm::vec2& p_first = ndc_points[0];
             const glm::vec2& p_second = ndc_points[1];

             m_vertices.push_back({p_last, p_first, p_second, 1.0f});
             m_vertices.push_back({p_last, p_first, p_second, -1.0f});
         }
     }
     m_is_dirty = true;
}

void cvglLineObject::update(const std::vector<cv::RotatedRect>& rects, float half_w, float half_h, float resize_factor)
{
     if (rects.empty()) return;

     // Each rect needs 5 input points, which generate 10 vertices (2 per point)
     // PLUS 2 degenerate vertices if we are appending to an existing strip (handled below)
     
     // To optimize, we should reserve enough space once
     size_t total_verts_needed = rects.size() * 10;
     
     // Degenerate triangles for breaks between rects or previous geometry
     size_t existing_count = m_vertices.size();
     if (existing_count > 0) total_verts_needed += 2; // Connection to first rect
     if (rects.size() > 1) total_verts_needed += (rects.size() - 1) * 2; // Connections between rects
     
     m_vertices.reserve(existing_count + total_verts_needed);

     for (size_t r = 0; r < rects.size(); ++r)
     {
         const auto& rect = rects[r];
         
         cv::Point2f pts[4];
         rect.points(pts);

         // --- Cache NDC Points ---
         glm::vec2 ndc_points[4];
         for(int i=0; i<4; ++i) {
             ndc_points[i] = cvgl::toNDC(pts[i], half_w, half_h);
         }

         // --- Degenerate Triangle Link ---
         // If we are not the very first vertex in the buffer, handle strip break
         if (!m_vertices.empty()) {
             // Repeat last vertex of previous geometry
             m_vertices.push_back(m_vertices.back());
             
             // We need the first vertex of the NEW geometry for the second degenerate point.
             // The new geometry starts at index 0 (prev) of the loop (i=0)
             // i=0: curr=0, prev=3, next=1.
             // We used cvgl::toNDC(pts[3]...) as prev.
             glm::vec2 p0_curr = ndc_points[0];
             glm::vec2 p0_prev = ndc_points[3];
             glm::vec2 p0_next = ndc_points[1];
             
             m_vertices.push_back({p0_prev, p0_curr, p0_next, 1.0f});
         }

         // Generate 5 points for closed loop (0, 1, 2, 3, 0)
         for (int i = 0; i <= 4; ++i)
         {
             int curr_idx = i % 4;
             int prev_idx = (i - 1 + 4) % 4;
             int next_idx = (i + 1) % 4;

             const glm::vec2& p_curr = ndc_points[curr_idx];
             const glm::vec2& p_prev = ndc_points[prev_idx];
             const glm::vec2& p_next = ndc_points[next_idx];

             m_vertices.push_back({p_prev, p_curr, p_next, 1.0f});
             m_vertices.push_back({p_prev, p_curr, p_next, -1.0f});
         }
     }
     m_is_dirty = true;
}

void cvglLineObject::update(const std::vector<cv::Mat>& all_contours, const std::vector<std::vector<cv::Vec4i>>& defects, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor)
{
    // No-op. Defects are now handled exclusively by cvglDefectsObject.
    // This override exists only to satisfy the cvglObjectBase interface.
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

void cvglLineObject::update(const std::vector<cv::Mat>& all_contours, const std::vector<int>& contour_idx, float half_w, float half_h, float resize_factor, bool closed)
{
     if (contour_idx.empty()) return;

     // 1. Calculate total vertices needed to reserve memory once
     size_t total_verts_needed = 0;
     size_t existing_count = m_vertices.size();
     
     // Count valid polygons and estimate vertex count
     size_t valid_polys = 0;
     for (int idx : contour_idx) {
         if (idx < 0 || idx >= (int)all_contours.size()) continue;
         const auto& mat = all_contours[idx];
         if (mat.empty() || mat.total() < 2) continue;
         
         valid_polys++;
         total_verts_needed += mat.total() * 2; // 2 vertices per point
         if (closed) total_verts_needed += 2; // For closing segment
     }

     // Degenerate triangles for breaks
     if (valid_polys > 0) {
         if (existing_count > 0) total_verts_needed += 2; // Connection from previous geometry
         if (valid_polys > 1) total_verts_needed += (valid_polys - 1) * 2; // Connections between polygons
     }

     m_vertices.reserve(existing_count + total_verts_needed);


     // 2. Generate Geometry
     bool first_poly = (existing_count == 0);

     // Reuse conversion helper
     std::vector<glm::vec2> local_ndc;

     for (int idx : contour_idx) {
         if (idx < 0 || idx >= (int)all_contours.size()) continue;
         const auto& mat = all_contours[idx];
         
         if (mat.empty() || mat.total() < 2) continue;

         size_t n_points = mat.total();
         int depth = mat.depth();
         
         if (local_ndc.size() < n_points) local_ndc.resize(n_points);

         if (depth == CV_32S) {
             const cv::Point* pts = mat.ptr<cv::Point>();
             for(size_t i=0; i<n_points; ++i) {
                 local_ndc[i] = cvgl::toNDC(pts[i], half_w, half_h);
             }
         } else if (depth == CV_32F) {
             const cv::Point2f* pts = mat.ptr<cv::Point2f>();
             for(size_t i=0; i<n_points; ++i) {
                 local_ndc[i] = cvgl::toNDC(pts[i], half_w, half_h);
             }
         }

         // Add connections
         if (!first_poly) {
             if (!m_vertices.empty()) {
                  m_vertices.push_back(m_vertices.back());
                  
                  glm::vec2 p_curr = local_ndc[0];
                  glm::vec2 p_prev = local_ndc[0]; 
                  if (closed) p_prev = local_ndc[n_points - 1]; // Use last point tangent? Approximated.
                  
                  // For the "degenerate" connector, the next point IS current point (to create zero-area)
                  // but for the START of the new strip, we need valid tangent.
                  
                  // Wait, degenerate triangle logic:
                  // 1. Repeat last of prev (done)
                  // 2. Repeat first of next (done below)
                  
                  // Actually, we just need to push the first vertex of the new strip TWICE to start it?
                  // No, standard degenerate strip is: ... P_last, P_last, P_new_first, P_new_first ...
                  
                  // So we take P_new_first fully formed (with its tangent info).
                  
                  size_t i = 0;
                  size_t prev_i = (i > 0) ? i - 1 : i;
                  size_t next_i = (i < n_points - 1) ? i + 1 : i;
                  if (closed) { prev_i = n_points - 1; next_i = 1; } // Correct closed indexing for i=0

                  const glm::vec2& p_curr_real = local_ndc[i];
                  const glm::vec2& p_prev_real = local_ndc[prev_i];
                  const glm::vec2& p_next_real = local_ndc[next_i];
                  
                  m_vertices.push_back({p_prev_real, p_curr_real, p_next_real, 1.0f});
             }
         }
         
         first_poly = false;

         // Generate strip
         for (size_t i = 0; i < n_points; ++i)
         {
             size_t prev_i = (i > 0) ? i - 1 : i;
             size_t next_i = (i < n_points - 1) ? i + 1 : i;

             if (closed) {
                 prev_i = (i > 0) ? i - 1 : n_points - 1;
                 next_i = (i < n_points - 1) ? i + 1 : 0;
             }

             const glm::vec2& p_curr = local_ndc[i];
             const glm::vec2& p_prev = local_ndc[prev_i];
             const glm::vec2& p_next = local_ndc[next_i];

             m_vertices.push_back({p_prev, p_curr, p_next, 1.0f});
             m_vertices.push_back({p_prev, p_curr, p_next, -1.0f});
         }
         
         if (closed && n_points > 1) {
             const glm::vec2& p_curr = local_ndc[0];
             const glm::vec2& p_prev = local_ndc[n_points - 1];
             const glm::vec2& p_next = local_ndc[1];
             
             m_vertices.push_back({p_prev, p_curr, p_next, 1.0f});
             m_vertices.push_back({p_prev, p_curr, p_next, -1.0f});
         }
     }
     m_is_dirty = true;
}
