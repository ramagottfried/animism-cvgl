#include "cvglRenderer.hpp"
#include "cvglStandardObject.h" // Include the concrete object types
#include "cvglLineObject.h"
#include "RendererTags.h"

using namespace cvgl;

// --- Core Lifecycle & Shader Management ---
// This part is mostly correct, so we'll keep it as is.
bool cvglRenderer::init(const std::string& shader_dir_path)
{
    std::string base_path = shader_dir_path;
    if (!base_path.empty() && base_path.back() != '/') {
        base_path += '/';
    }
    registerShader(tag::Screen, std::make_unique<cvglShader>(base_path + "basic_vertex.vs", base_path + "crop_fragment.fs"));
    registerShader(tag::Line, std::make_unique<cvglShader>(base_path + "thick_line.vs", base_path + "thick_line.fs", base_path + "thick_line.gs"));
    registerShader(tag::Solid, std::make_unique<cvglShader>(base_path + "basic_vertex.vs", base_path + "solid_color.fs"));
    registerShader(tag::LineExtrude, std::make_unique<cvglShader>(base_path + "line_extrude.vs", base_path + "solid_color.fs"));

    if (!getShader(tag::Screen) || !getShader(tag::Line) || !getShader(tag::Solid) || !getShader(tag::LineExtrude)) {
        std::cerr << "FATAL: cvglRenderer failed to load one or more default shaders." << std::endl;
        return false;
    }
    return true;
}

void cvglRenderer::registerShader(const std::string& name, std::unique_ptr<cvglShader> shader)
{
    if (shader && shader->getID() != 0) {
        m_shaders[name] = std::move(shader);
    } else {
        std::cerr << "Warning: Attempted to register an invalid shader named: " << name << std::endl;
    }
}

cvglShader* cvglRenderer::getShader(const std::string& name)
{
    auto it = m_shaders.find(name);
    if (it != m_shaders.end()) {
        return it->second.get();
    }
    return nullptr;
}


// --- Drawable Management (The Factory) ---
void cvglRenderer::registerDrawable(
    const std::string& name,
    DrawingStyle style,
    const std::vector<float>& default_color,
    bool enabled_by_default,
    bool is_static,
    int draw_order,
    const std::string& shader_name)
{
    Drawable& d = m_drawables[name];
    d.name = name;
    d.style = style;
    d.color = default_color;
    d.enabled = enabled_by_default;
    d.draw_mode = (style == DrawingStyle::LINE) ? GL_LINES : GL_TRIANGLES;
    d.is_static = is_static;
    d.draw_order = draw_order;
    d.line_width = 1.0f;

    d.shader_name = shader_name.empty() ? ((style == DrawingStyle::LINE) ? tag::Line : tag::Solid) : shader_name;

    // === FACTORY LOGIC ===
    // Create the correct concrete mesh object based on the shader.
    if (d.shader_name == tag::LineExtrude) {
        d.mesh = std::make_unique<cvglLineObject>();
        d.draw_mode = GL_TRIANGLE_STRIP; // This shader requires a triangle strip
    } else {
        d.mesh = std::make_unique<cvglStandardObject>();
        d.draw_mode = (style == DrawingStyle::LINE) ? GL_LINES : GL_TRIANGLES;
    }
    // =====================

    // Special case for the full-screen quad used for video frames
    if (name == "frame")
    {
        if (auto* standard_mesh = dynamic_cast<cvglStandardObject*>(d.mesh.get()))
        {
            standard_mesh->addVertex({-1.0f,  1.0f, 0.0f}, {0.0f, 0.0f}); // Top-Left
            standard_mesh->addVertex({ 1.0f,  1.0f, 0.0f}, {1.0f, 0.0f}); // Top-Right
            standard_mesh->addVertex({ 1.0f, -1.0f, 0.0f}, {1.0f, 1.0f}); // Bottom-Right
            standard_mesh->addVertex({ 1.0f, -1.0f, 0.0f}, {1.0f, 1.0f}); // Bottom-Right
            standard_mesh->addVertex({-1.0f, -1.0f, 0.0f}, {0.0f, 1.0f}); // Bottom-Left
            standard_mesh->addVertex({-1.0f,  1.0f, 0.0f}, {0.0f, 0.0f}); // Top-Left
            standard_mesh->upload(); // Upload the static geometry once
        }
    }
    m_draw_order_dirty = true;
}

void cvglRenderer::draw(const glm::mat4& transform, float aspectRatio, int windowHeight)
{
    if (m_draw_order_dirty) {
        sortDrawables();
    }
    // --- PERFORMANCE FIX: All std::cout calls have been removed from this loop ---
    for (const auto* d : m_draw_order_cache)
    {
        if (!d->enabled || !d->mesh || d->mesh->getVertexCount() == 0) continue;

        if (d->style == DrawingStyle::FILLED && d->mesh->getIndexCount() == 0 && d->name != "frame") {
            continue;
        }

        cvglShader* current_shader = getShader(d->shader_name);
        if (!current_shader) continue;

        current_shader->use();
        current_shader->setMat4("transform_matrix", transform);

        if (d->shader_name == tag::LineExtrude) {
            current_shader->setVec4("solid_color", d->color[0], d->color[1], d->color[2], d->color[3]);
            float normalized_thickness = d->line_width / ((float)windowHeight / 2.0f);
            current_shader->setFloat("line_width", normalized_thickness);
            current_shader->setFloat("aspect_ratio", aspectRatio);
        }
        else if (d->shader_name == tag::Solid) {
            current_shader->setVec4("solid_color", d->color[0], d->color[1], d->color[2], d->color[3]);
        }
        else if (d->shader_name == tag::Screen) {
            d->texture->bind();
        }
        else if (d->shader_name == tag::Line) {
            current_shader->setVec4("line_color", d->color[0], d->color[1], d->color[2], d->color[3]);
            float normalized_thickness = d->line_width / ((float)windowHeight / 2.0f);
            current_shader->setFloat("line_width", normalized_thickness);
            current_shader->setFloat("aspect_ratio", aspectRatio);
        }

        d->mesh->draw(d->draw_mode);
    }
}

// --- Geometry Updaters (Decoupled and Specialized) ---

void cvglRenderer::updateNormalized(const std::string& name, const std::vector<cv::Point2f>& ndc_points, bool closed)
{
    auto it = m_drawables.find(name);
    if (it == m_drawables.end()) return;
    Drawable& d = it->second;
    if (!d.enabled || !d.mesh) return;

    // Safely downcast to the standard object to call its specific methods
    if (auto* standard_mesh = dynamic_cast<cvglStandardObject*>(d.mesh.get()))
    {
        //standard_mesh->clear();
        if (d.style == DrawingStyle::LINE) {
            if (ndc_points.size() < 2) return;
            for (size_t i = 0; i < ndc_points.size() - 1; ++i) {
                standard_mesh->addVertex({ndc_points[i].x, ndc_points[i].y, 0.f}, {0.f, 0.f});
                standard_mesh->addVertex({ndc_points[i+1].x, ndc_points[i+1].y, 0.f}, {0.f, 0.f});
            }
            if (closed) {
                standard_mesh->addVertex({ndc_points.back().x, ndc_points.back().y, 0.f}, {0.f, 0.f});
                standard_mesh->addVertex({ndc_points.front().x, ndc_points.front().y, 0.f}, {0.f, 0.f});
            }
        } else { // FILLED
            for (const auto& p : ndc_points) {
                standard_mesh->addVertex({p.x, p.y, 0.0f}, {0.0f, 0.0f});
            }
            standard_mesh->triangulate();
        }
 //       standard_mesh->upload(); // Upload the new data to the GPU
    }
}

void cvglRenderer::updateWithThickLine(const std::string& name, const std::vector<cv::Point2f>& ndc_points, bool closed)
{
    auto it = m_drawables.find(name);
    if (it == m_drawables.end() || ndc_points.size() < 2) return;
    Drawable& d = it->second;
    if (!d.enabled || !d.mesh) return;

    std::vector<LineVertex> vertices;
    vertices.reserve(ndc_points.size() * 2 + (closed ? 2 : 0));

    for (size_t i = 0; i < ndc_points.size(); ++i) {
        glm::vec2 current = { ndc_points[i].x, ndc_points[i].y };
        glm::vec2 prev = (i > 0) ? glm::vec2{ndc_points[i-1].x, ndc_points[i-1].y} : current;
        glm::vec2 next = (i < ndc_points.size() - 1) ? glm::vec2{ndc_points[i+1].x, ndc_points[i+1].y} : current;

        if (closed) {
            prev = (i == 0) ? glm::vec2{ndc_points.back().x, ndc_points.back().y} : glm::vec2{ndc_points[i-1].x, ndc_points[i-1].y};
            next = (i == ndc_points.size() - 1) ? glm::vec2{ndc_points.front().x, ndc_points.front().y} : glm::vec2{ndc_points[i+1].x, ndc_points[i+1].y};
        }
        vertices.push_back({ prev, current, next, -1.0f });
        vertices.push_back({ prev, current, next,  1.0f });
    }
    if (closed && !vertices.empty()) { // Close the loop for triangle strip
        vertices.push_back(vertices[0]);
        vertices.push_back(vertices[1]);
    }

    // Safely downcast to call the specialized upload method
    if (auto* line_mesh = dynamic_cast<cvglLineObject*>(d.mesh.get())) {
        line_mesh->addVertices(vertices);
    }
}

void cvglRenderer::uploadAllDynamic()
{
    for (auto const& [name, d] : m_drawables) {
        if (!d.is_static && d.mesh) {
            d.mesh->upload();
        }
    }
}

// --- Delegating Updaters ---
// These functions convert data and then call one of the core updaters above.

void cvglRenderer::update(const std::string& name, const std::vector<cv::Point2f>& points, float half_w, float half_h, float resize_factor, /* float aspect_ratio, */ bool closed)
{
    auto it = m_drawables.find(name);
    if (it == m_drawables.end() || !it->second.mesh) return;
    Drawable& d = it->second;

    std::vector<cv::Point2f> ndc_points;
    ndc_points.reserve(points.size());
    const float frame_width = half_w * 2.0f;
    const float frame_height = half_h * 2.0f;

    for(const auto& p : points) {
        float ndc_x = (p.x / frame_width) * 2.f - 1.f;
        float ndc_y = 1.f - (p.y / frame_height) * 2.f; // Invert Y
        ndc_points.emplace_back(ndc_x, ndc_y);
    }

    // 3. Dispatch to the correct specialized updater based on the mesh type.
    //    This makes the renderer robust and flexible.
    if (dynamic_cast<cvglLineObject*>(d.mesh.get()))
    {
        this->updateWithThickLine(name, ndc_points, closed);
    }
    else if (dynamic_cast<cvglStandardObject*>(d.mesh.get()))
    {
        this->updateNormalized(name, ndc_points, closed);
    }
}

void cvglRenderer::update(const std::string& name, const cv::Mat& points, float half_w, float half_h, float resize_factor, /* float aspect_ratio, */ bool closed)
{
    if (points.empty()) return;
    std::vector<cv::Point2f> pixel_points;
    pixel_points.reserve(points.total());
    for (int i = 0; i < points.total(); ++i) {
        pixel_points.push_back(points.at<cv::Point2f>(i));
    }
    // Remove the argument from the call to the other update function.
    this->update(name, pixel_points, half_w, half_h, resize_factor, closed);
}


void cvglRenderer::updateWithQuad(const std::string& name, const cv::Rect2f& normalized_rect, const cv::Rect2f& tex_coords)
{
    auto it = m_drawables.find(name);
    if (it == m_drawables.end()) return;
    Drawable& d = it->second;
    if (!d.enabled || !d.mesh) return;

    if (auto* standard_mesh = dynamic_cast<cvglStandardObject*>(d.mesh.get()))
    {
        standard_mesh->clear();
        float left = normalized_rect.x * 2.0f - 1.0f;
        float right = (normalized_rect.x + normalized_rect.width) * 2.0f - 1.0f;
        float top = 1.0f - (normalized_rect.y * 2.0f);
        float bottom = 1.0f - ((normalized_rect.y + normalized_rect.height) * 2.0f);

        float u1 = tex_coords.x, v1 = tex_coords.y;
        float u2 = tex_coords.x + tex_coords.width, v2 = tex_coords.y + tex_coords.height;

        standard_mesh->addVertex({left, bottom, 0.0f}, {u1, v2});
        standard_mesh->addVertex({right, bottom, 0.0f}, {u2, v2});
        standard_mesh->addVertex({right, top, 0.0f}, {u2, v1});
        standard_mesh->addVertex({right, top, 0.0f}, {u2, v1});
        standard_mesh->addVertex({left, top, 0.0f}, {u1, v1});
        standard_mesh->addVertex({left, bottom, 0.0f}, {u1, v2});
        standard_mesh->upload();
    }
}

void cvglRenderer::updateWithBezier(const std::string& name, const std::vector<cv::Point2f>& control_points, int resolution)
{
    if (control_points.size() != 4) return;
    std::vector<cv::Point2f> ndc_points;
    ndc_points.reserve(resolution + 1);
    for (int i = 0; i <= resolution; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(resolution);
        float one_minus_t = 1.0f - t;
        cv::Point2f p = (one_minus_t * one_minus_t * one_minus_t) * control_points[0] +
                      (3.0f * one_minus_t * one_minus_t * t) * control_points[1] +
                      (3.0f * one_minus_t * t * t) * control_points[2] +
                      (t * t * t) * control_points[3];
        ndc_points.emplace_back(p.x * 2.f - 1.f, p.y * 2.f - 1.f);
    }
    this->updateNormalized(name, ndc_points, false);
}


// --- Property Setters & Helpers ---
void cvglRenderer::setEnabled(const std::string& name, bool is_enabled) { if (m_drawables.count(name)) m_drawables[name].enabled = is_enabled; }
void cvglRenderer::setColor(const std::string& name, const std::vector<float>& color) { if (m_drawables.count(name)) m_drawables[name].color = color; }
void cvglRenderer::setStyle(const std::string& name, const DrawingStyle style) { if (m_drawables.count(name)) m_drawables[name].style = style; }
void cvglRenderer::setLineWidth(const std::string& name, float width) { if (m_drawables.count(name)) m_drawables[name].line_width = width; }
void cvglRenderer::setTexture(const std::string& name, const cv::Mat& mat) { if (m_drawables.count(name)) m_drawables[name].texture->setTexture(mat); }
void cvglRenderer::clearDynamic() const { for (auto const& [name, d] : m_drawables) { if (!d.is_static && d.mesh) d.mesh->clear(); } }

void cvglRenderer::sortDrawables()
{
    m_draw_order_cache.clear();
    m_draw_order_cache.reserve(m_drawables.size());
    for (auto& pair : m_drawables) {
        m_draw_order_cache.push_back(&pair.second);
    }
    std::sort(m_draw_order_cache.begin(), m_draw_order_cache.end(), [](const Drawable* a, const Drawable* b) {
        return a->draw_order < b->draw_order;
    });
    m_draw_order_dirty = false;
}
