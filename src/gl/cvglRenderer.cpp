#include "cvglRenderer.hpp"



void cvglRenderer::registerDrawable(
    const std::string& name,
    DrawingStyle style,
    const std::vector<float>& default_color,
    bool enabled_by_default,
    bool is_static,
    int draw_order)
{
    m_drawables[name].name = name; // Store the name
    m_drawables[name].style = style;
    m_drawables[name].color = default_color;
    m_drawables[name].enabled = enabled_by_default;
    m_drawables[name].draw_mode = (style == DrawingStyle::LINE) ? GL_TRIANGLE_STRIP : GL_TRIANGLES;
    m_drawables[name].texture->setTexture(default_color);
    m_drawables[name].is_static = is_static;
    m_drawables[name].draw_order = draw_order;

    m_draw_order_dirty = true; // <-- SET THE FLAG INSTEAD
}

void cvglRenderer::sortDrawables()
{
    m_draw_order_cache.clear();
    m_draw_order_cache.reserve(m_drawables.size());
    for (auto& pair : m_drawables) {
        m_draw_order_cache.push_back(&pair.second);
    }

    std::sort(m_draw_order_cache.begin(), m_draw_order_cache.end(),
        [](const Drawable* a, const Drawable* b) {
            return a->draw_order < b->draw_order;
        });

    m_draw_order_dirty = false;
}

void cvglRenderer::setEnabled(const std::string& name, bool is_enabled) {
    if (m_drawables.count(name)) m_drawables[name].enabled = is_enabled;
}

void cvglRenderer::setColor(const std::string& name, const std::vector<float>& color) {
    if (m_drawables.count(name))
    {
        m_drawables[name].color = color;
        m_drawables[name].texture->setTexture(color);
    }
}

void cvglRenderer::setTexture(const std::string& name, const cv::Mat& mat)
{
    if (m_drawables.count(name))
    {
        m_drawables[name].texture->setTexture(mat);
    }
}

void cvglRenderer::setStyle(const std::string& name, const DrawingStyle style) {
    if (m_drawables.count(name))
    {
        m_drawables[name].style = style;
    }
}

void cvglRenderer::setLineWidth(const std::string& name, float width) {
    if (m_drawables.count(name)) m_drawables[name].line_width = width;
}

void cvglRenderer::clearDynamic()
{
    for (auto& pair : m_drawables) {
        if (!pair.second.is_static) {
            pair.second.mesh->clear();
        }
    }
}

void cvglRenderer::updateWithQuad(
    const std::string& name,
    const cv::Rect2f& normalized_rect,
    const cv::Rect2f& tex_coords)
{
    if (!m_drawables.count(name)) return;

    Drawable& d = m_drawables.at(name);
    if (!d.enabled) return;

    // Define the position and texture coordinate corners
    float x1 = normalized_rect.x;
    float y1 = normalized_rect.y;
    float x2 = normalized_rect.x + normalized_rect.width;
    float y2 = normalized_rect.y + normalized_rect.height;

    float tx1 = tex_coords.x;
    float ty1 = tex_coords.y;
    float tx2 = tex_coords.x + tex_coords.width;
    float ty2 = tex_coords.y + tex_coords.height;

    // Build the 6 vertices for the two triangles that form the quad
    std::vector<cvglVertex> quad_vertices = {
        // Triangle 1
        {{x1, y2, 0.0f}, {tx1, ty1}}, // Top-left
        {{x2, y2, 0.0f}, {tx2, ty1}}, // Top-right
        {{x2, y1, 0.0f}, {tx2, ty2}}, // Bottom-right
        // Triangle 2
        {{x2, y1, 0.0f}, {tx2, ty2}}, // Bottom-right
        {{x1, y1, 0.0f}, {tx1, ty2}}, // Bottom-left
        {{x1, y2, 0.0f}, {tx1, ty1}}  // Top-left
    };

    // Use the generic update method to supply the generated vertices
    this->update(name, quad_vertices);
}

void cvglRenderer::update(const std::string& name, const std::vector<cvglVertex>& vertices)
{
    if (!m_drawables.count(name) || vertices.empty()) return;

    Drawable& d = m_drawables.at(name);
    if (!d.enabled) return;

    d.mesh->clear();
    d.mesh->newObj(d.draw_mode);
    for (const auto& v : vertices) {
        d.mesh->addVertex(v);
    }

    d.mesh->endObj();
}

// The new core update method for pixel-space points
void cvglRenderer::update(
    const std::string& name,
    const cv::Mat& points,
    float half_w,
    float half_h,
    float resize_factor,
    float aspect_ratio)
{
    if (!m_drawables.count(name) || points.empty()) return;

    Drawable& d = m_drawables.at(name);
    if (!d.enabled) return;

    // NOTE: This block relies on the cvgl:: helper functions to correctly call
    // newObj() and endObj() internally, which is consistent with their design.
    if (d.style == DrawingStyle::LINE) {
        cvgl::pointMatToPolygonLineVertex(points, d.mesh, half_w, half_h, d.line_width * resize_factor);
    } else { // FILLED
        cvgl::pointMatToVertex(points, d.mesh, half_w, half_h);
        d.mesh->triangulate();
    }
}

// Implementation for the Point2f vector overload.
void cvglRenderer::update(
    const std::string& name,
    const std::vector<cv::Point2f>& points,
    float half_w,
    float half_h,
    float resize_factor,
    float aspect_ratio)
{
    if (!m_drawables.count(name) || points.empty()) return;

    Drawable& d = m_drawables.at(name);
    if (!d.enabled) return;

    // This block calls the correct helper for this data type.
    // It assumes the style is LINE, which is appropriate for this specific overload.
    cvgl::linePointsToPolygon(points, d.mesh, half_w, half_h, d.line_width * resize_factor, true);
}

// Overload for normalized points
void cvglRenderer::updateNormalized(const std::string& name, const cv::Mat& points, float aspect_ratio)
{
    if (!m_drawables.count(name) || points.empty()) return;

    Drawable& d = m_drawables.at(name);
    if (!d.enabled) return;

    if (d.style == DrawingStyle::LINE) {
        // This helper function is assumed to manage newObj/endObj correctly.
        std::vector<cv::Point2f> pts;
        points.copyTo(pts);
        cvgl::linePointsToPolygon(pts, d.mesh, 0, 0, d.line_width, true);
    } else { // FILLED
        // FIX: This manual loop also needs to follow the newObj/endObj pattern.
        d.mesh->newObj(d.draw_mode);
        for (int i = 0; i < points.total(); ++i) {
            cv::Point2f p = points.at<cv::Point2f>(i);
            d.mesh->addVertex(cvglVertex({{p.x, p.y, 0.0f}, {0.0f, 0.0f}}));
        }
        d.mesh->endObj();
        d.mesh->triangulate();
    }
}

void cvglRenderer::updateNormalized(
    const std::string& name,
    const std::vector<cv::Point2f>& normalized_points,
    float half_w,
    float half_h,
    float resize_factor,
    float aspect_ratio)
{
    if (!m_drawables.count(name) || normalized_points.empty()) return;

    // 1. Scale normalized (0,1) points to pixel space
    std::vector<cv::Point2f> pixel_points;
    pixel_points.reserve(normalized_points.size());
    const float frame_width = half_w * 2.0f;
    const float frame_height = half_h * 2.0f;

    for(const auto& p : normalized_points) {
        pixel_points.emplace_back(p.x * frame_width, p.y * frame_height);
    }

    // 2. Call the existing update method that works with pixel-space points.
    // This correctly passes the pixel-space points to the next stage of the pipeline.
    this->update(name, pixel_points, half_w, half_h, resize_factor, aspect_ratio);
}

// --- Helper functions for Bézier calculations ---
static cv::Point2f getQuadraticBezierPoint(const std::vector<cv::Point2f>& points, float t) {
    const float u = 1.0f - t;
    const float tt = t * t;
    const float uu = u * u;

    cv::Point2f p = uu * points[0];      // (1-t)^2 * P0
    p += 2.0f * u * t * points[1]; // 2(1-t)t * P1
    p += tt * points[2];           // t^2 * P2
    return p;
}

static cv::Point2f getCubicBezierPoint(const std::vector<cv::Point2f>& points, float t) {
    const float u = 1.0f - t;
    const float tt = t * t;
    const float uu = u * u;
    const float uuu = uu * u;
    const float ttt = tt * t;

    cv::Point2f p = uuu * points[0];      // (1-t)^3 * P0
    p += 3.0f * uu * t * points[1];   // 3(1-t)^2t * P1
    p += 3.0f * u * tt * points[2];  // 3(1-t)t^2 * P2
    p += ttt * points[3];             // t^3 * P3
    return p;
}

void cvglRenderer::updateWithBezier(
    const std::string& name,
    const std::vector<cv::Point2f>& control_points,
    int resolution,
    float half_w,
    float half_h,
    float resize_factor,
    float aspect_ratio)
{
    // We only support quadratic (3 points) and cubic (4 points) for now.
    if (!m_drawables.count(name) || (control_points.size() != 3 && control_points.size() != 4)) {
        return;
    }

    std::vector<cv::Point2f> curve_points;
    curve_points.reserve(resolution + 1);

    for (int i = 0; i <= resolution; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(resolution);
        if (control_points.size() == 3) {
            curve_points.push_back(getQuadraticBezierPoint(control_points, t));
        } else { // size == 4
            curve_points.push_back(getCubicBezierPoint(control_points, t));
        }
    }

    // The control points from Lua are normalized, so the generated curve points are also normalized.
    // We can reuse the existing updateNormalized method to handle scaling and rendering.
    this->updateNormalized(name, curve_points, half_w, half_h, resize_factor, aspect_ratio);
}


void cvglRenderer::draw(cvglShader& shader, const glm::mat4& transform)
{
    if (m_draw_order_dirty) {
        sortDrawables();
    }

    shader.use();
    shader.setMat4("transform_matrix", transform);

    for (const auto* d : m_draw_order_cache) {
        if (d->enabled && d->mesh->getVertexCount() > 0) {
            d->mesh->bind();
            d->texture->bind();
            d->mesh->draw(d->draw_mode);
        }
    }
}
