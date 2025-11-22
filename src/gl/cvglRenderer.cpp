#include "cvglRenderer.hpp"

// --- Initialization and Shader Management (Unchanged) ---
bool cvglRenderer::init(const std::string& shader_dir_path)
{
    // Ensure the path has a trailing slash for correct concatenation
    std::string base_path = shader_dir_path;
    if (!base_path.empty() && base_path.back() != '/') {
        base_path += '/';
    }

    // Load default shaders and register them by name using the full path
    registerShader("screen", std::make_unique<cvglShader>(base_path + "basic_vertex.vs", base_path + "crop_fragment.fs"));
    registerShader("line", std::make_unique<cvglShader>(base_path + "thick_line.vs", base_path + "thick_line.fs", base_path + "thick_line.gs"));

    // Check if defaults loaded correctly
    if (!getShader("screen") || !getShader("line")) {
        std::cerr << "FATAL: cvglRenderer failed to load its default shaders." << std::endl;
        return false;
    }

    // Set default texture unit for the default screen shader
    getShader("screen")->use();
    getShader("screen")->setInt("framebuffer_tex", 0);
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
    if (m_shaders.count(name)) {
        return m_shaders.at(name).get();
    }
    return nullptr;
}

// --- Drawable Registration and Property Setters (Unchanged) ---
void cvglRenderer::registerDrawable(
    const std::string& name,
    DrawingStyle style,
    const std::vector<float>& default_color,
    bool enabled_by_default,
    bool is_static,
    int draw_order,
    const std::string& shader_name)
{
    m_drawables[name].name = name;
    m_drawables[name].style = style;
    m_drawables[name].color = default_color;
    m_drawables[name].enabled = enabled_by_default;
    // THIS IS CORRECT: Set the primitive type for the draw call
    m_drawables[name].draw_mode = (style == DrawingStyle::LINE) ? GL_LINES : GL_TRIANGLES;
    m_drawables[name].texture->setTexture(default_color);
    m_drawables[name].is_static = is_static;
    m_drawables[name].draw_order = draw_order;

    if (!shader_name.empty()) {
        m_drawables[name].shader_name = shader_name;
    } else {
        m_drawables[name].shader_name = (style == DrawingStyle::LINE) ? "line" : "screen";
    }

    // --- Initialize the frame geometry on registration ---
    // If this is the special "frame" drawable, create its full-screen quad now.
    if (name == "frame")
    {
        Drawable& d = m_drawables.at(name);
        d.mesh->clear();

        // A full-screen quad is made of two triangles (6 vertices).
        // Positions are in NDC [-1, 1]. Texture coordinates are in [0, 1].
        // We flip the texture's Y-coordinate (1-y) to match OpenGL's convention.

        // Triangle 1
        d.mesh->addVertex(cvglVertex({{-1.0f, -1.0f, 0.0f}, {0.0f, 1.0f}})); // Bottom-left
        d.mesh->addVertex(cvglVertex({{ 1.0f, -1.0f, 0.0f}, {1.0f, 1.0f}})); // Bottom-right
        d.mesh->addVertex(cvglVertex({{ 1.0f,  1.0f, 0.0f}, {1.0f, 0.0f}})); // Top-right

        // Triangle 2
        d.mesh->addVertex(cvglVertex({{ 1.0f,  1.0f, 0.0f}, {1.0f, 0.0f}})); // Top-right
        d.mesh->addVertex(cvglVertex({{-1.0f,  1.0f, 0.0f}, {0.0f, 0.0f}})); // Top-left
        d.mesh->addVertex(cvglVertex({{-1.0f, -1.0f, 0.0f}, {0.0f, 1.0f}})); // Bottom-left

    }

    m_draw_order_dirty = true;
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

// --- Property Setters (Unchanged) ---
void cvglRenderer::setEnabled(const std::string& name, bool is_enabled) { if (m_drawables.count(name)) m_drawables[name].enabled = is_enabled; }
void cvglRenderer::setColor(const std::string& name, const std::vector<float>& color) { if (m_drawables.count(name)) { m_drawables[name].color = color; m_drawables[name].texture->setTexture(color); } }
void cvglRenderer::setStyle(const std::string& name, const DrawingStyle style) { if (m_drawables.count(name)) { m_drawables[name].style = style; } }
void cvglRenderer::setLineWidth(const std::string& name, float width) { if (m_drawables.count(name)) m_drawables[name].line_width = width; }
void cvglRenderer::clearDynamic() { for (auto& pair : m_drawables) { if (!pair.second.is_static) pair.second.mesh->clear(); } }

void cvglRenderer::setTexture(const std::string& name, const cv::Mat& mat) {
    if (m_drawables.count(name)) {
        m_drawables[name].texture->setTexture(mat);
    }
}

// in cvglRenderer.cpp

// This function now expects points that are ALREADY in NDC [-1, 1] space.
// It no longer performs any coordinate conversion.
void cvglRenderer::updateNormalized(
    const std::string& name,
    const std::vector<cv::Point2f>& ndc_points,
    bool closed)
{
    // --- Guard Clauses ---
    if (!m_drawables.count(name) || ndc_points.empty()) return;
    Drawable& d = m_drawables.at(name);
    if (!d.enabled) return;

    // --- Geometry Generation ---
    if (d.style == DrawingStyle::LINE)
    {
        if (ndc_points.size() < 2) return;
        for (size_t i = 0; i < ndc_points.size() - 1; ++i)
        {
            const auto& p1 = ndc_points[i];
            const auto& p2 = ndc_points[i+1];
            d.mesh->addVertex(cvglVertex({{p1.x, p1.y, 0.f}, {0.f, 0.f}}));
            d.mesh->addVertex(cvglVertex({{p2.x, p2.y, 0.f}, {0.f, 0.f}}));
        }
        if (closed && ndc_points.size() > 1)
        {
            const auto& p_last = ndc_points.back();
            const auto& p_first = ndc_points.front();
            d.mesh->addVertex(cvglVertex({{p_last.x, p_last.y, 0.f}, {0.f, 0.f}}));
            d.mesh->addVertex(cvglVertex({{p_first.x, p_first.y, 0.f}, {0.f, 0.f}}));
        }
    }
    else // FILLED
    {
        for (const auto& p : ndc_points) {
            d.mesh->addVertex(cvglVertex({{p.x, p.y, 0.0f}, {0.0f, 0.0f}}));
        }
        d.mesh->triangulate();
    }
}

// This function (for analysis data) now converts directly to NDC,
// preserving the Y-axis orientation relative to the video frame.
void cvglRenderer::update(
    const std::string& name,
    const std::vector<cv::Point2f>& points,
    float half_w,
    float half_h,
    float resize_factor,
    float aspect_ratio,
    bool closed)
{
    std::vector<cv::Point2f> ndc_points;
    ndc_points.reserve(points.size());
    const float frame_width = half_w * 2.0f;
    const float frame_height = half_h * 2.0f;

    for(const auto& p : points) {
        float ndc_x = (p.x / frame_width) * 2.f - 1.f;
        // This formula keeps y=0 at the top of the screen.
        float ndc_y = 1.f - (p.y / frame_height) * 2.f;
        ndc_points.emplace_back(ndc_x, ndc_y);
    }
    // Call the new, simpler updateNormalized
    this->updateNormalized(name, ndc_points, closed);
}

// This function (for Lua Bezier curves) now converts directly to NDC,
// inverting the Y-axis to match the Lua coordinate system.
void cvglRenderer::updateWithBezier(
    const std::string& name,
    const std::vector<cv::Point2f>& control_points,
    int resolution)
{
    if (control_points.size() != 4) return;

    std::vector<cv::Point2f> ndc_points;
    ndc_points.reserve(resolution + 1);

    for (int i = 0; i <= resolution; ++i)
    {
        float t = static_cast<float>(i) / static_cast<float>(resolution);
        float one_minus_t = 1.0f - t;

        // Cubic Bezier formula
        cv::Point2f p = (one_minus_t * one_minus_t * one_minus_t) * control_points[0] +
                      (3.0f * one_minus_t * one_minus_t * t) * control_points[1] +
                      (3.0f * one_minus_t * t * t) * control_points[2] +
                      (t * t * t) * control_points[3];

        // Convert the generated [0,1] point to NDC, inverting Y
        float ndc_x = p.x * 2.f - 1.f;
        float ndc_y = p.y * 2.f - 1.f; // This formula makes y=0 the bottom of the screen
        ndc_points.emplace_back(ndc_x, ndc_y);
    }

    // A Bezier curve is an open line, so 'closed' is always false.
    this->updateNormalized(name, ndc_points, false);
}

// Also update the other update overloads to match the new pattern
void cvglRenderer::update(
    const std::string& name,
    const cv::Mat& points,
    float half_w,
    float half_h,
    float resize_factor,
    float aspect_ratio,
    bool closed)
{
    if (!m_drawables.count(name) || points.empty()) return;

    std::vector<cv::Point2f> pixel_points;
    pixel_points.reserve(points.total());
     for (int i = 0; i < points.total(); ++i) {
        pixel_points.push_back(points.at<cv::Point2f>(i));
    }
    // Delegate to the main update function which now handles the correct conversion
    this->update(name, pixel_points, half_w, half_h, resize_factor, aspect_ratio, closed);
}

// You can likely remove the updateNormalized(cv::Mat) overload now,
// as it's no longer used and adds complexity. If you keep it, it would also
// need to be updated to convert to NDC.



// This function allows for drawing pre-defined textured quads.
void cvglRenderer::updateWithQuad(const std::string& name, const cv::Rect2f& normalized_rect, const cv::Rect2f& tex_coords)
{
    if (!m_drawables.count(name)) return;

    Drawable& d = m_drawables.at(name);
    if (!d.enabled) return;

    // Convert normalized [0,1] rect to NDC [-1,1]
    float left = normalized_rect.x * 2.0f - 1.0f;
    float right = (normalized_rect.x + normalized_rect.width) * 2.0f - 1.0f;
    // Invert Y for OpenGL coordinate system
    float top = 1.0f - (normalized_rect.y * 2.0f);
    float bottom = 1.0f - ((normalized_rect.y + normalized_rect.height) * 2.0f);

    // Get texture coordinates
    float u1 = tex_coords.x;
    float v1 = tex_coords.y;
    float u2 = tex_coords.x + tex_coords.width;
    float v2 = tex_coords.y + tex_coords.height;

    // Triangle 1
    d.mesh->addVertex(cvglVertex({{left, bottom, 0.0f}, {u1, v2}}));
    d.mesh->addVertex(cvglVertex({{right, bottom, 0.0f}, {u2, v2}}));
    d.mesh->addVertex(cvglVertex({{right, top, 0.0f}, {u2, v1}}));

    // Triangle 2
    d.mesh->addVertex(cvglVertex({{right, top, 0.0f}, {u2, v1}}));
    d.mesh->addVertex(cvglVertex({{left, top, 0.0f}, {u1, v1}}));
    d.mesh->addVertex(cvglVertex({{left, bottom, 0.0f}, {u1, v2}}));
}

// This is a "power-user" function to directly add raw vertex data.
void cvglRenderer::update(const std::string& name, const std::vector<cvglVertex>& vertices)
{
    if (!m_drawables.count(name)) return;

    Drawable& d = m_drawables.at(name);
    if (!d.enabled) return;

    for (const auto& vertex : vertices)
    {
        d.mesh->addVertex(vertex);
    }
}

// --- The Draw Call ---

void cvglRenderer::draw(const glm::mat4& transform, int windowHeight)
{
    if (m_draw_order_dirty) {
        sortDrawables();
    }

    for (const auto* d : m_draw_order_cache)
    {
        if (!d->enabled || d->mesh->getVertexCount() == 0) continue;

        cvglShader* current_shader = getShader(d->shader_name);
        if (!current_shader) {
            std::cerr << "Warning: Drawable '" << d->name << "' requested missing shader '" << d->shader_name << "'. Skipping." << std::endl;
            continue;
        }

        current_shader->use();
        current_shader->setMat4("transform_matrix", transform);

        if (d->shader_name == "line") {
            current_shader->setVec4("line_color", d->color[0], d->color[1], d->color[2], d->color[3]);

            // --- Use the dynamic window height ---
            // Provide a sane fallback if height is zero to prevent division by zero.
            float height = (windowHeight > 0) ? (float)windowHeight : 720.0f;
            float normalized_thickness = d->line_width / height;
            current_shader->setFloat("line_thickness", normalized_thickness);
        }
        else // "screen" shader or other custom shaders
        {
            if (d->name == "frame") {
                current_shader->setBool("is_video_frame", true);
            } else {
                current_shader->setBool("is_video_frame", false);
            }
            current_shader->setFloat("alpha_power", 1.8f); // A better default for alpha curve
            d->texture->bind();
        }

        // --- Use the new upload/draw pattern ---

        // 1. Upload the mesh data to the GPU, but only if it's "dirty" (has changed).
        d->mesh->upload();

        // 2. Draw the mesh. The draw() method now handles its own VAO binding.
        d->mesh->draw(d->draw_mode);
    }
}
