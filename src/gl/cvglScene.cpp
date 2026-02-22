#include "cvglScene.hpp"
#include "StandardShaderSpecs.hpp"
#include "cvglLineObject.h"
#include "cvglStandardObject.h"
#include "cvglDefectsObject.h"
#include <algorithm>

bool cvglScene::init(const std::string &shader_dir_path)
{
  // 1. Define all the shader blueprints for the application.
  defineShaderSpecs();

  // 2. Load the actual shader programs using the blueprints.
  if (!loadShaders(shader_dir_path))
  {
    return false;
  }

  // 3. Create and initialize the renderer.
  m_renderer = std::make_unique<cvglRenderer>();
  if (!m_renderer->init())
  {
    return false;
  }

  // 4. Pass the loaded shaders to the renderer.
  for (auto &[name, shader] : m_shaders)
  {
    m_renderer->registerShader(name, std::move(shader));
  }

  // 5. Register all default drawable objects.
  registerDrawable(object::Frame, DrawingStyle::FILLED, ScreenShaderSpec::tag::Name, {1, 1, 1, 1},
                   true, true, 0);
  registerDrawable(object::TexturedContour, DrawingStyle::FILLED, ScreenShaderSpec::tag::Name,
                   {1, 1, 1, 1}, false, false, 6);
  registerDrawable(object::AutoContour, DrawingStyle::FILLED, SolidShaderSpec::tag::Name,
                   {1., 0.5, 1.0, 0.2}, false, false, 5);
  registerDrawable(object::AutoHull, DrawingStyle::LINE, LineExtrudeShaderSpec::tag::Name,
                   {1.0, 0.0, 1.0, 1.0}, true, false, 10);
  registerDrawable(object::AutoHullFilled, DrawingStyle::FILLED, SolidShaderSpec::tag::Name,
                   {1.0, 0.0, 1.0, 0.3}, true, false, 9); // Draw filled hull behind outline (order 9 < 10)
  registerDrawable(object::AutoMinRect, DrawingStyle::LINE, LineExtrudeShaderSpec::tag::Name,
                   {1.0, 1.0, 1.0, 0.9}, true, false, 11);
  registerDrawable(object::LuaShape, DrawingStyle::LINE, LineExtrudeShaderSpec::tag::Name,
                   {1.0, 1.0, 0.0, 1.0}, true, false, 15);
  registerDrawable(object::LuaBezier, DrawingStyle::LINE, LineExtrudeShaderSpec::tag::Name,
                   {0.0, 1.0, 1.0, 1.0}, true, false, 16);
  registerDrawable(object::Defects, DrawingStyle::FILLED, SolidShaderSpec::tag::Name,
                   {1.0, 1.0, 1.0, 0.5}, true, false, 20);

  // Mask overlay for threshold/canny visualization (textured fullscreen quad)
  registerDrawable(object::Mask, DrawingStyle::FILLED, MaskOverlayShaderSpec::tag::Name,
                   {1.0, 0.0, 1.0, 0.8}, false, true, 5); // draw after frame, before contours

  // 6. Create geometry for static objects
  // We pass inverted Y texture coordinates (y=1, height=-1) to flip the video frame vertically.
  updateWithQuad(object::Frame, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
  updateWithQuad(object::Mask, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));

  uploadAllStatic();

  std::cout << "Scene and objects initialized." << std::endl;

  return true;
}

void cvglScene::uploadAllStatic()
{
  for (auto const &[name, d] : m_drawables)
  {
    if (d.is_static && d.mesh)
      d.mesh->upload();
  }
}

void cvglScene::render(const glm::mat4 &transform, float aspectRatio, int windowHeight)
{
  if (m_draw_order_dirty)
  {
    sortDrawables();
  }
  RenderContext context = {aspectRatio, windowHeight};
  m_renderer->draw(m_draw_order_cache, m_shader_specs, transform, context);
}

void cvglScene::defineShaderSpecs()
{
  // Create and store the blueprint for each shader program.
  m_shader_specs[SolidShaderSpec::tag::Name] = std::make_unique<SolidShaderSpec>();
  m_shader_specs[ScreenShaderSpec::tag::Name] = std::make_unique<ScreenShaderSpec>();
  m_shader_specs[LineExtrudeShaderSpec::tag::Name] = std::make_unique<LineExtrudeShaderSpec>();
  m_shader_specs[MaskOverlayShaderSpec::tag::Name] = std::make_unique<MaskOverlayShaderSpec>();
}

bool cvglScene::loadShaders(const std::string &shader_dir_path)
{
  std::string base_path = shader_dir_path;
  if (!base_path.empty() && base_path.back() != '/')
  {
    base_path += '/';
  }

  for (const auto &[name, spec] : m_shader_specs)
  {
    auto shader = spec->createShader(base_path);
    if (!shader || !shader->getProgram())
    {
      std::cerr << "FATAL: Failed to create or load shader: " << name << std::endl;
      return false;
    }
    m_shaders[name] = std::move(shader);
  }

  std::cout << "All shaders loaded successfully." << std::endl;
  return true;
}

void cvglScene::registerDrawable(const std::string &name, DrawingStyle style,
                                 const std::string &shader_name,
                                 const std::vector<float> &default_color, bool enabled_by_default,
                                 bool is_static, int draw_order)
{
  Drawable &d = m_drawables[name];
  d.name = name;
  d.style = style;
  d.enabled = enabled_by_default;
  d.is_static = is_static;
  d.draw_order = draw_order;
  d.shader_name = shader_name;
  d.draw_mode = (style == DrawingStyle::LINE) ? GL_LINES : GL_TRIANGLES;

  // Use the spec to create the correct attributes struct
  if (m_shader_specs.count(shader_name))
  {
    const auto &spec = m_shader_specs.at(shader_name);
    d.attributes = spec->createAttributes();

    // Set default color if the attributes struct supports it
    if (default_color.size() == 4)
    {
      // Use the public setColor method to handle this polymorphically but directly.
      setColor(name, default_color);
    }
  }

  // Create the correct concrete mesh object based on the shader.
  if (name == object::Defects)
  {
    d.mesh = std::make_unique<cvglDefectsObject>();
  }
  else if (shader_name == LineExtrudeShaderSpec::tag::Name)
  {
    d.mesh = std::make_unique<cvglLineObject>();
    d.draw_mode = GL_TRIANGLE_STRIP;
  }
  else
  {
    d.mesh = std::make_unique<cvglStandardObject>();
  }

  m_draw_order_dirty = true;
}

void cvglScene::setEnabled(const std::string &name, bool is_enabled)
{
  if (m_drawables.count(name))
    m_drawables[name].enabled = is_enabled;
}

void cvglScene::setColor(const std::string &name, const std::vector<float> &color)
{
  if (m_drawables.count(name) && color.size() == 4)
  {
    Drawable &d = m_drawables.at(name);
    glm::vec4 new_color = {color[0], color[1], color[2], color[3]};

    // Based on the shader name, we know the concrete attribute type.
    if (d.shader_name == SolidShaderSpec::tag::Name)
    {
      static_cast<SolidShaderSpec::Attributes *>(d.attributes.get())->color = new_color;
    }
    else if (d.shader_name == LineExtrudeShaderSpec::tag::Name)
    {
      static_cast<LineExtrudeShaderSpec::Attributes *>(d.attributes.get())->color = new_color;
    }
  }
}

void cvglScene::setLineWidth(const std::string &name, float width)
{
  if (m_drawables.count(name))
  {
    Drawable &d = m_drawables.at(name);
    if (d.shader_name == LineExtrudeShaderSpec::tag::Name)
    {
      static_cast<LineExtrudeShaderSpec::Attributes *>(d.attributes.get())->width = width;
    }
  }
}

float cvglScene::getMaskInvert() const
{
  if (m_drawables.count(object::Mask))
  {
    const Drawable &d = m_drawables.at(object::Mask);
    if (d.shader_name == MaskOverlayShaderSpec::tag::Name)
    {
      return static_cast<MaskOverlayShaderSpec::Attributes *>(d.attributes.get())->invert;
    }
  }
  return 0.0f;
}

bool cvglScene::isMaskEnabled() const
{
  if (m_drawables.count(object::Mask))
  {
    return m_drawables.at(object::Mask).enabled;
  }
  return false;
}

void cvglScene::setTexture(const std::string &name, const cv::Mat &mat)
{
  if (m_drawables.count(name))
    m_drawables[name].texture->setTexture(mat);
}

void cvglScene::clearDynamic() const
{
  for (auto const &[name, d] : m_drawables)
  {
    if (!d.is_static && d.mesh)
      d.mesh->clear();
  }
}

void cvglScene::uploadAllDynamic()
{
  for (auto const &[name, d] : m_drawables)
  {
    if (!d.is_static && d.mesh)
      d.mesh->upload();
  }
}

void cvglScene::updateGeometry(const std::string &name,
                               const std::vector<std::vector<cv::Point2f>> &polygons, float half_w,
                               float half_h, float resize_factor, bool closed)
{
  // The Scene's only job is to dispatch the call to the correct mesh object.
  if (m_drawables.count(name) && m_drawables.at(name).mesh)
  {
    if (!m_drawables.at(name).enabled) return;
    m_drawables.at(name).mesh->update(polygons, half_w, half_h, resize_factor, closed);
  }
}

void cvglScene::updateGeometry(const std::string &name,
                               const std::vector<cv::Mat> &polygons, float half_w,
                               float half_h, float resize_factor, bool closed)
{
  if (m_drawables.count(name) && m_drawables.at(name).mesh)
  {
    if (!m_drawables.at(name).enabled) return;
    m_drawables.at(name).mesh->update(polygons, half_w, half_h, resize_factor, closed);
  }
}

void cvglScene::updateGeometry(const std::string &name,
                               const std::vector<cv::RotatedRect> &rects, float half_w,
                               float half_h, float resize_factor)
{
  if (m_drawables.count(name) && m_drawables.at(name).mesh)
  {
    if (!m_drawables.at(name).enabled) return;
    m_drawables.at(name).mesh->update(rects, half_w, half_h, resize_factor);
  }
}

void cvglScene::updateGeometry(const std::string &name,
                               const std::vector<cv::Mat> &all_contours, 
                               const std::vector<std::vector<cv::Vec4i>>& defects,
                               const std::vector<int>& contour_idx,
                               float half_w, float half_h, float resize_factor)
{
  if (m_drawables.count(name) && m_drawables.at(name).mesh)
  {
    if (!m_drawables.at(name).enabled) return;
    m_drawables.at(name).mesh->update(all_contours, defects, contour_idx, half_w, half_h, resize_factor);
  }
}

void cvglScene::updateFromAnalysis(const AnalysisResults &results, float resize_factor)
{
  clearDynamic();

  float half_w = results.data.halfW;
  float half_h = results.data.halfH;

  // Cache these for Lua geometry updates
  m_cached_half_w = half_w;
  m_cached_half_h = half_h;
  m_cached_resize_factor = resize_factor;

  // Update geometry for all line-based objects
  // NEW: Pass hullP_vec (vector<Mat>) directly. It matches the valid contours 1:1.
  updateGeometry(object::AutoHull, results.data.hullP_vec, half_w, half_h, resize_factor, true);
  updateGeometry(object::AutoHullFilled, results.data.hullP_vec, half_w, half_h, resize_factor, true);
  
  // NEW: Pass minRect_vec (vector<RotatedRect>) directly.
  updateGeometry(object::AutoMinRect, results.data.minRect_vec, half_w, half_h, resize_factor);

  // AutoContour: Pass contours (vector<Mat>) directly
  // We must extract only the valid contours referenced by contour_idx.
  // Using cv::Mat in vector is efficient (shallow copy).
  // AutoContour: Pass contours (vector<Mat>) directly via index
  // We use the new overload to avoid creating the temporary valid_contours vector.
  updateGeometry(object::AutoContour, results.data.contours, results.data.contour_idx, half_w, half_h, resize_factor, true);
  // Note: Don't force-enable here - let OSC control it via /contour/enable



  updateGeometry(object::Defects, results.data.contours, results.data.defects_vec, results.data.contour_idx, half_w, half_h, resize_factor);
  // updateGeometry(object::Dots, ...); // Removed

  uploadAllDynamic();
}



void cvglScene::updateWithQuad(const std::string &name, const cv::Rect2f &normalized_rect,
                               const cv::Rect2f &tex_coords)
{
  if (m_drawables.count(name))
  {
    // The Scene knows that only a cvglStandardObject can handle a quad update.
    if (auto *std_mesh = dynamic_cast<cvglStandardObject *>(m_drawables.at(name).mesh.get()))
    {
      std_mesh->updateWithQuad(normalized_rect, tex_coords);
    }
  }
}

void cvglScene::sortDrawables()
{
  m_draw_order_cache.clear();
  for (const auto &[name, d] : m_drawables)
  {
    m_draw_order_cache.push_back(&d);
  }
  std::sort(m_draw_order_cache.begin(), m_draw_order_cache.end(),
            [](const Drawable *a, const Drawable *b) { return a->draw_order < b->draw_order; });
  m_draw_order_dirty = false;
}

std::vector<Parameter> cvglScene::getParameters()
{
  std::vector<Parameter> final_params;



  // Iterate through all drawable objects in the scene
  for (auto &[obj_name, drawable] : m_drawables)
  {
      if (drawable.mesh) {
          auto mesh_params = drawable.mesh->getParameters();
          final_params.insert(final_params.end(), mesh_params.begin(), mesh_params.end());
      }
    // Find the shader spec for this drawable
    if (m_shader_specs.count(drawable.shader_name))
    {
      const auto &spec = m_shader_specs.at(drawable.shader_name);

      // Get the parameter definitions from the spec
      auto param_defs = spec->getParameterDefs();

      // Assemble the final, usable parameters
      for (const auto &def : param_defs)
      {
        // Use the factory to create a setter that captures this specific drawable's attributes
        // Construct the hierarchical OSC address, using shorter names for auto-objects.
        std::string base_address = obj_name;
        if (obj_name == object::AutoContour)
          base_address = "contour";
        if (obj_name == object::AutoHull)
          base_address = "hull";
        if (obj_name == object::AutoHullFilled)
          base_address = "hull/filled";
        if (obj_name == object::AutoMinRect)
          base_address = "minrect";
        if (obj_name == object::Defects)
          base_address = "defects";

        // ... and so on for other auto objects

        std::string address = "/" + base_address + "/" + def.address;

        // Skip manually defined parameters to avoid invalid duplicates without type/getters
        if (address == "/mask/invert") continue; 

        auto final_setter = def.setter_factory(drawable.attributes.get());
        final_params.push_back({address, def.description, final_setter});
      }
    }
  }

  // Add handlers handle that are not tied to a specific shader, but to the object itself
  // We use [this] capture for getters and setters.
  
  final_params.push_back({"/contour/enable", "Enable/disable auto contour.", 
                          [this](const auto &v) { this->setEnabled(object::AutoContour, v.getInt() > 0); },
                          ParamType::BOOLEAN,
                          [this]() { return m_drawables.count(object::AutoContour) ? (m_drawables.at(object::AutoContour).enabled ? 1.0f : 0.0f) : 0.0f; },
                          nullptr, 0.0f, 1.0f});

  final_params.push_back({"/hull/enable", "Enable/disable convex hull.", 
                          [this](const auto &v) { this->setEnabled(object::AutoHull, v.getInt() > 0); },
                          ParamType::BOOLEAN,
                          [this]() { return m_drawables.count(object::AutoHull) ? (m_drawables.at(object::AutoHull).enabled ? 1.0f : 0.0f) : 0.0f; },
                          nullptr, 0.0f, 1.0f});


  final_params.push_back({"/hull/filled/enable", "Enable/disable filled convex hull.", 
                          [this](const auto &v) { this->setEnabled(object::AutoHullFilled, v.getInt() > 0); },
                          ParamType::BOOLEAN,
                          [this]() { return m_drawables.count(object::AutoHullFilled) ? (m_drawables.at(object::AutoHullFilled).enabled ? 1.0f : 0.0f) : 0.0f; },
                          nullptr, 0.0f, 1.0f});
                          
  final_params.push_back({"/minrect/enable", "Enable/disable minimum area rectangle.",
                          [this](const auto &v) { this->setEnabled(object::AutoMinRect, v.getInt() > 0); },
                          ParamType::BOOLEAN,
                          [this]() { return m_drawables.count(object::AutoMinRect) ? (m_drawables.at(object::AutoMinRect).enabled ? 1.0f : 0.0f) : 0.0f; },
                          nullptr, 0.0f, 1.0f});
                          
  final_params.push_back({"/defects/enable", "Enable/disable convexity defects.",
                          [this](const auto &v) { this->setEnabled(object::Defects, v.getInt() > 0); },
                          ParamType::BOOLEAN,
                          [this]() { return m_drawables.count(object::Defects) ? (m_drawables.at(object::Defects).enabled ? 1.0f : 0.0f) : 0.0f; },
                          nullptr, 0.0f, 1.0f});
  

                          
  final_params.push_back({"/mask/enable", "Enable/disable mask overlay.", 
                          [this](const auto &v) { this->setEnabled(object::Mask, v.getInt() > 0); },
                          ParamType::BOOLEAN,
                          [this]() { return m_drawables.count(object::Mask) ? (m_drawables.at(object::Mask).enabled ? 1.0f : 0.0f) : 0.0f; },
                          nullptr, 0.0f, 1.0f});
                          
  final_params.push_back({"/mask/invert", "Invert the mask display (0=normal, 1=inverted).",
                          [this](const auto &v) {
                               // This needs to set the uniform on the mask attributes
                               if (m_drawables.count(object::Mask) && m_drawables.at(object::Mask).shader_name == MaskOverlayShaderSpec::tag::Name) {
                                   auto* attr = static_cast<MaskOverlayShaderSpec::Attributes *>(m_drawables.at(object::Mask).attributes.get());
                                   attr->invert = v.getInt() > 0 ? 1.0f : 0.0f;
                               }
                          },
                          ParamType::BOOLEAN,
                          [this]() { return getMaskInvert(); },
                          nullptr, 0.0f, 1.0f});
                          
  // Lua Drawables
  final_params.push_back({"/lua_shape/enable", "Enable/disable lua shape.", 
                          [this](const auto &v) { this->setEnabled(object::LuaShape, v.getInt() > 0); },
                          ParamType::BOOLEAN,
                          [this]() { return m_drawables.count(object::LuaShape) ? (m_drawables.at(object::LuaShape).enabled ? 1.0f : 0.0f) : 0.0f; },
                          nullptr, 0.0f, 1.0f});
  final_params.push_back(
      {"/lua_shape/points", "Set lua shape points (x1,y1,x2,y2,...).", [this](const auto &v)
       {
         std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
         m_lua_shape_points.clear();
         size_t count = v.size();
         for (size_t i = 0; i + 1 < count; i += 2)
         {
           m_lua_shape_points.emplace_back(v.template get<float>(i), v.template get<float>(i + 1));
         }
         m_lua_shape_dirty = true;
       }});

  // lua_bezier
  final_params.push_back({"/lua_bezier/enable", "Enable/disable lua bezier.", [this](const auto &v)
                          { this->setEnabled(object::LuaBezier, v.getInt() > 0); }});
  final_params.push_back({"/lua_bezier/resolution", "Set bezier curve resolution.",
                          [this](const auto &v)
                          {
                            std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
                            m_lua_bezier_resolution = v.getInt();
                          }});
  final_params.push_back({"/lua_bezier/points", "Set lua bezier control points (x1,y1,x2,y2,...).",
                          [this](const auto &v)
                          {
                            std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
                            m_lua_bezier_points.clear();
                            size_t count = v.size();
                            for (size_t i = 0; i + 1 < count; i += 2)
                            {
                              m_lua_bezier_points.emplace_back(v.template get<float>(i),
                                                               v.template get<float>(i + 1));
                            }
                            m_lua_bezier_dirty = true;
                          }});

  return final_params;
}

/**
 * @brief Recursively calculates a point on a Bezier curve for a given t.
 * @param points The control points defining the curve.
 * @param t The parameter, from 0.0 to 1.0.
 * @return The calculated point on the curve.
 */
static cv::Point2f getBezierPoint(const std::vector<cv::Point2f> &points, float t)
{
  if (points.size() == 1)
  {
    return points[0];
  }
  std::vector<cv::Point2f> interpolated_points;
  interpolated_points.reserve(points.size() - 1);
  for (size_t i = 0; i < points.size() - 1; ++i)
  {
    float x = (1.0f - t) * points[i].x + t * points[i + 1].x;
    float y = (1.0f - t) * points[i].y + t * points[i + 1].y;
    interpolated_points.emplace_back(x, y);
  }
  return getBezierPoint(interpolated_points, t);
}

void cvglScene::updateWithBezier(const std::string &name,
                                 const std::vector<cv::Point2f> &control_points, int resolution,
                                 float half_w, float half_h, float resize_factor)
{
  if (control_points.empty() || resolution <= 0)
  {
    // Clear the object if there are no points
    updateGeometry(name, std::vector<std::vector<cv::Point2f>>{}, half_w, half_h, resize_factor);
    return;
  }

  std::vector<cv::Point2f> curve_points;
  curve_points.reserve(resolution + 1);
  for (int i = 0; i <= resolution; ++i)
  {
    float t = static_cast<float>(i) / static_cast<float>(resolution);
    curve_points.push_back(getBezierPoint(control_points, t));
  }

  // Use the unified update path, passing the generated curve as a single polygon.
  updateGeometry(name, {curve_points}, half_w, half_h, resize_factor, false);
}

void cvglScene::applyLuaGeometry()
{
  std::lock_guard<std::mutex> lock(m_lua_geometry_lock);

  float frame_w = m_cached_half_w * 2.0f;
  float frame_h = m_cached_half_h * 2.0f;

  // Apply pending lua_shape geometry
  if (m_lua_shape_dirty && !m_lua_shape_points.empty())
  {
    // Scale from 0-1 normalized coords to pixel coords
    std::vector<cv::Point2f> scaled_points;
    scaled_points.reserve(m_lua_shape_points.size());
    for (const auto &p : m_lua_shape_points)
    {
      scaled_points.emplace_back(p.x * frame_w, p.y * frame_h);
    }

    updateGeometry(object::LuaShape, {scaled_points}, m_cached_half_w, m_cached_half_h,
                   m_cached_resize_factor, false);
    // Upload to GPU
    if (m_drawables.count(object::LuaShape) && m_drawables.at(object::LuaShape).mesh)
      m_drawables.at(object::LuaShape).mesh->upload();
    m_lua_shape_dirty = false;
  }

  // Apply pending lua_bezier geometry
  if (m_lua_bezier_dirty && !m_lua_bezier_points.empty())
  {
    // Scale from 0-1 normalized coords to pixel coords
    std::vector<cv::Point2f> scaled_points;
    scaled_points.reserve(m_lua_bezier_points.size());
    for (const auto &p : m_lua_bezier_points)
    {
      scaled_points.emplace_back(p.x * frame_w, p.y * frame_h);
    }

    updateWithBezier(object::LuaBezier, scaled_points, m_lua_bezier_resolution, m_cached_half_w,
                     m_cached_half_h, m_cached_resize_factor);
    // Upload to GPU
    if (m_drawables.count(object::LuaBezier) && m_drawables.at(object::LuaBezier).mesh)
      m_drawables.at(object::LuaBezier).mesh->upload();
    m_lua_bezier_dirty = false;
  }
}

void cvglScene::updateGeometry(const std::string &name,
                               const std::vector<cv::Mat> &all_contours, 
                               const std::vector<int>& contour_idx,
                               float half_w, float half_h, float resize_factor, bool closed)
{
  if (m_drawables.count(name) && m_drawables.at(name).mesh)
  {
    if (!m_drawables.at(name).enabled) return;
    m_drawables.at(name).mesh->update(all_contours, contour_idx, half_w, half_h, resize_factor, closed);
  }
}
