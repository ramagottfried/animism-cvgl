#include "gl/scene/Scene.hpp"
#include "gl/scene/SceneHelpers.hpp"
#include "gl/FillMesh.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include <algorithm>
#include <iostream>

using scene_helpers::readTextFile;
using scene_plan::ChainEntry;
using scene_plan::EntryKind;
using scene_plan::Names;
using scene_plan::Plan;
using scene_plan::RenderInfo;

bool Scene::init(const std::vector<std::string> &shader_paths, glm::ivec2 screen_size)
{
  GLint max_texture = 0, max_renderbuffer = 0;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_texture);
  glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &max_renderbuffer);
  const int limit = std::min(max_texture, max_renderbuffer);
  if (screen_size.x < 1 || screen_size.y < 1 || screen_size.x > limit || screen_size.y > limit)
  {
    std::cerr << "FATAL: screen.size " << screen_size.x << "x" << screen_size.y
              << " exceeds this GPU's maximum " << limit << std::endl;
    return false;
  }
  try
  {
    m_screen = std::make_unique<Screen>(screen_size.x, screen_size.y);
  }
  catch (const std::exception &e)
  {
    std::cerr << "FATAL: screen " << screen_size.x << "x" << screen_size.y << ": " << e.what()
              << std::endl;
    return false;
  }
  m_screen_size = screen_size;

  m_shader_paths = shader_paths;
  m_resolved.clear();
  // 1. Define all the shader blueprints for the application.
  defineShaderSpecs();

  // 2. Load the actual shader programs using the blueprints.
  if (!loadShaders())
  {
    return false;
  }

  // The prelude is read like a built-in's file: without it no operation could compile.
  m_prelude_path = resolveShaderFile("engine/isf_prelude.glsl");
  if (m_prelude_path.empty())
  {
    reportMissingShaderFile("engine/isf_prelude.glsl", "the ISF prelude");
    return false;
  }
  if (!readTextFile(m_prelude_path, m_prelude))
  {
    std::cerr << "FATAL: cannot read the ISF prelude: " << m_prelude_path << std::endl;
    return false;
  }

  // 3. Create and initialize the renderer.
  m_renderer = std::make_unique<Renderer>();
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
  registerDrawable({.name = object::Frame,
                    .shader = ScreenShaderSpec::tag::Name,
                    .enabled = true,
                    .is_static = true,
                    .draw_order = 0,
                    .camera_space = true});
  // Layers (each shows a named tex): after the frame, before the contours.
  static const char *const layer_prefix[4] = {"layer/1", "layer/2", "layer/3", "layer/4"};
  for (int i = 0; i < 4; ++i)
    registerDrawable({.name = object::Layer[i],
                      .shader = FillShaderSpec::tag::Name,
                      .color = glm::vec4(1.0f, 0.0f, 1.0f, 0.8f),
                      .is_static = true,
                      .draw_order = 2 + i,
                      .osc_prefix = layer_prefix[i]});
  registerDrawable({.name = object::AutoContour,
                    .shader = FillShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 0.5f, 1.0f, 0.2f),
                    .draw_order = 6,
                    .osc_prefix = "contour",
                    .camera_space = true});
  // The filled hull draws behind its outline.
  registerDrawable({.name = object::AutoHullFilled,
                    .shader = FillShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 0.0f, 1.0f, 0.3f),
                    .enabled = true,
                    .draw_order = 9,
                    .osc_prefix = "hull/filled",
                    .camera_space = true});
  registerDrawable({.name = object::AutoHull,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 0.0f, 1.0f, 1.0f),
                    .enabled = true,
                    .draw_order = 10,
                    .osc_prefix = "hull",
                    .camera_space = true});
  registerDrawable({.name = object::AutoMinRect,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 1.0f, 1.0f, 0.9f),
                    .enabled = true,
                    .draw_order = 11,
                    .osc_prefix = "minrect",
                    .camera_space = true});
  registerDrawable({.name = object::LuaShape,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 1.0f, 0.0f, 1.0f),
                    .enabled = true,
                    .is_static = true,
                    .draw_order = 15});
  registerDrawable({.name = object::LuaBezier,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(0.0f, 1.0f, 1.0f, 1.0f),
                    .enabled = true,
                    .is_static = true,
                    .draw_order = 16});
  registerDrawable({.name = object::DefectLines,
                    .shader = SolidShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 1.0f, 1.0f, 0.5f),
                    .enabled = true,
                    .draw_order = 20,
                    .osc_prefix = "defect/line",
                    .camera_space = true});
  registerDrawable({.name = object::DefectDots,
                    .shader = SolidShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 1.0f, 1.0f, 0.5f),
                    .enabled = true,
                    .draw_order = 21,
                    .osc_prefix = "defect/dot",
                    .camera_space = true});

  m_feedback_attrs = m_shader_specs.at(FeedbackShaderSpec::tag::Name)->createAttributes();
  m_flow.init(*m_shader_specs.at(FlowShaderSpec::tag::Name));
  m_mix_attrs = m_shader_specs.at(MixShaderSpec::tag::Name)->createAttributes();
  for (const char *name : {LumakeyShaderSpec::tag::Name, MotionShaderSpec::tag::Name,
                           MaskCombineShaderSpec::tag::Name})
    m_masks.push_back({name, name, m_shader_specs.at(name)->createAttributes(), nullptr});
  // 1x1 targets holding one value; also a complete texture for any sampler with nothing to read.
  auto makeConstant = [](GLenum internal_format, GLenum format, const unsigned char *value)
  {
    auto fb = std::make_unique<Framebuffer>(1, 1, internal_format);
    GLint align = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, fb->getTexID());
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, format, GL_UNSIGNED_BYTE, value);
    glBindTexture(GL_TEXTURE_2D, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    return fb;
  };
  // No mask: value 1, coverage 0.
  const unsigned char absent[2] = {255, 0};
  m_absent_mask = makeConstant(GL_RG8, GL_RG, absent);
  // No colour: transparent black.
  const unsigned char none[4] = {0, 0, 0, 0};
  m_no_color = makeConstant(GL_RGBA8, GL_RGBA, none);
  m_quad = std::make_unique<FillMesh>();
  m_quad->updateWithQuad(cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 0, 1, 1));
  m_quad->upload();

  // 6. Create geometry for static objects
  // We pass inverted Y texture coordinates (y=1, height=-1) to flip the video frame vertically.
  updateWithQuad(object::Frame, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
  for (int i = 0; i < 4; ++i)
    updateWithQuad(object::Layer[i], cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));

  uploadAllStatic();

  std::cout << "Scene and objects initialized." << std::endl;

  return true;
}

void Scene::uploadAllStatic()
{
  for (auto const &[name, d] : m_drawables)
  {
    if (d.is_static && d.mesh)
      d.mesh->upload();
  }
}

void Scene::newCameraFrame(const cv::UMat &frame, double captureSeconds)
{
  if (flowInUse())
    m_flow.newCameraFrame(frame, captureSeconds);
  else
    m_flow.forget();
}

void Scene::render(float dt)
{
  applyShaderChanges();
  if (m_draw_order_dirty.exchange(false))
  {
    sortDrawables();
  }
  m_scene_time += dt;
  const RenderInfo info{*m_quad, m_scene_time};

  const Names nm = names();
  const Plan P = plan(nm);
  for (const auto &[key, message] : P.warnings)
    warnOnce(key, message);

  // What was made last frame is not this frame's.
  for (auto &m : m_masks)
    m.made = false;
  for (auto &[name, t] : m_targets)
    t.made = false;
  m_loop_made = false;
  m_mix_made = false;
  for (auto &op : m_ops)
    op.made = false;

  // Each source's map to the screen: the analysed one, and camera_<n> from its slot's frame. One
  // placementOf call per source gives the transform and the area copy, so the two agree for the
  // whole render even if OSC changes the area meanwhile.
  const glm::vec2 screen(m_screen_size);
  {
    const Placement placement = placementOf(m_analysis_camera);
    m_analysis_area = placement.area;
    m_analysis_to_screen =
        cameraToScreen(glm::vec2(m_analysis_size), screen, placement.area, placement.fit);
  }
  m_camera_to_screen.resize(m_camera_slots.size());
  m_camera_areas.resize(m_camera_slots.size());
  for (size_t n = 0; n < m_camera_slots.size(); ++n)
  {
    const Placement placement = placementOf(int(n));
    m_camera_areas[n] = placement.area;
    m_camera_to_screen[n] =
        cameraToScreen(glm::vec2(m_camera_slots[n].size), screen, placement.area, placement.fit);
  }
  // Camera-space velocity -> screen-space: the transform's scale, with Y flipped.
  m_vel_to_screen = glm::mat2(1.0f);
  if (m_analysis_to_screen)
    m_vel_to_screen = glm::mat2(m_analysis_to_screen->scale.x, 0, 0, -m_analysis_to_screen->scale.y);

  RenderContext context;
  context.screenAspect = float(m_screen_size.x) / float(m_screen_size.y);
  context.screenHeight = m_screen_size.y;
  context.pictureAspect = m_analysis_to_screen
                              ? float(m_analysis_size.x) / float(m_analysis_size.y)
                              : context.screenAspect;
  context.cameraToScreen = m_analysis_to_screen;
  if (m_analysis_to_screen)
  {
    // The area clamped to the screen, in pixels.
    const glm::vec4 &a = m_analysis_area;
    const float x0 = std::clamp(a.x, 0.0f, 1.0f), x1 = std::clamp(a.x + a.z, 0.0f, 1.0f);
    const float y0 = std::clamp(a.y, 0.0f, 1.0f), y1 = std::clamp(a.y + a.w, 0.0f, 1.0f);
    context.cameraScissor =
        regionPixels(glm::vec4(x0, y0, std::max(x1 - x0, 0.0f), std::max(y1 - y0, 0.0f)),
                     m_screen_size);
  }

  // The drawables whose into holds position, in draw order.
  auto drawInto = [&](int position)
  {
    m_pass_list.clear();
    for (const Drawable *d : m_draw_order_cache)
    {
      const auto it = P.into.find(d);
      if (it != P.into.end() &&
          std::find(it->second.begin(), it->second.end(), position) != it->second.end())
        m_pass_list.push_back(d);
    }
    m_renderer->draw(m_pass_list, m_shader_specs, context);
  };

  syncTargets(P);

  // Flow: a camera frame that arrived since the last render gives a new field.
  if (P.flow)
    m_flow.run(m_renderer->getShader(FlowShaderSpec::tag::Name), info);
  else
    m_flow.forget();
  const bool fresh = m_flow.fresh(info);

  // The sources, then each entry that runs, in /chain order.
  for (size_t i = 0; i < m_masks.size(); ++i)
    if (P.sources[i])
      runMaskPass(m_masks[i], nm, P, -1, fresh);
  for (int position = 0; position < P.screen(); ++position)
  {
    if (!P.runs[position])
      continue;
    const ChainEntry &entry = P.chain[position];
    switch (entry.kind)
    {
    case EntryKind::Target:
    {
      Target &target = m_targets.at(entry.name);
      target.fb->clear();
      target.made = true;
      resolveConsumers(nm, P, position);
      drawInto(position);
      break;
    }
    case EntryKind::Lumakey:
    case EntryKind::MaskCombine:
      runMaskPass(*findMask(entry.name), nm, P, position, fresh);
      break;
    case EntryKind::Feedback:
      runLoopPass(nm, P, position, dt, fresh);
      break;
    case EntryKind::Mix:
      runMixPass(nm, P, position);
      break;
    case EntryKind::User:
      runUserPass(m_ops[entry.op], nm, P, position, dt);
      break;
    }
  }

  // The screen, with the blend the rest of the app draws with. A pass above may have bound
  // another framebuffer, whether or not an entry ran.
  m_screen->bind();
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  m_screen->clear();
  resolveConsumers(nm, P, P.screen());
  drawInto(P.screen());
  m_screen->resolve();
  ++m_frame_index;
}

Scene::~Scene()
{
  // The watcher's thread calls into this scene: stop it before anything else goes.
  m_shader_watcher.reset();
}

void Scene::registerDrawable(const DrawableConfig &config)
{
  Drawable &d = m_drawables[config.name];
  d.name = config.name;
  d.osc_prefix = config.osc_prefix.empty() ? config.name : config.osc_prefix;
  d.enabled = config.enabled;
  d.is_static = config.is_static;
  d.draw_order = config.draw_order;
  d.camera_space = config.camera_space;
  d.shader_name = config.shader;
  {
    std::lock_guard<std::mutex> lock(m_names_lock);
    m_names.to[config.name] = "screen";
  }

  const auto spec = m_shader_specs.find(config.shader);
  if (spec == m_shader_specs.end())
  {
    std::cerr << "[Scene] drawable '" << config.name << "' names unknown shader '"
              << config.shader << "'" << std::endl;
    d.mesh = std::make_unique<FillMesh>();
  }
  else
  {
    d.attributes = spec->second->createAttributes();
    d.mesh = spec->second->createMesh();
    d.draw_mode = spec->second->drawMode();
    if (config.color)
      d.attributes->setColor(*config.color);
  }

  m_draw_order_dirty = true;
}

void Scene::setEnabled(const std::string &name, bool is_enabled)
{
  if (m_drawables.count(name))
    m_drawables[name].enabled = is_enabled;
}

void Scene::clearDynamic() const
{
  for (auto const &[name, d] : m_drawables)
  {
    if (!d.is_static && d.mesh)
      d.mesh->clear();
  }
}

void Scene::uploadAllDynamic()
{
  for (auto const &[name, d] : m_drawables)
  {
    if (!d.is_static && d.mesh)
      d.mesh->upload();
  }
}

void Scene::updateGeometry(const std::string &name,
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


void Scene::updateFromAnalysis(const AnalysisResults &results, float resize_factor)
{
  clearDynamic();

  float half_w = results.data.halfW;
  float half_h = results.data.halfH;

  m_geometry_extractor.build(results.data, m_drawables, resize_factor, m_defect);

  uploadAllDynamic();
}



void Scene::updateWithQuad(const std::string &name, const cv::Rect2f &normalized_rect,
                               const cv::Rect2f &tex_coords)
{
  if (m_drawables.count(name))
  {
    // The Scene knows that only a FillMesh can handle a quad update.
    if (auto *std_mesh = dynamic_cast<FillMesh *>(m_drawables.at(name).mesh.get()))
    {
      std_mesh->updateWithQuad(normalized_rect, tex_coords);
    }
  }
}

void Scene::sortDrawables()
{
  // Each order is read once: the /order setter may change one on another thread mid-sort, and a
  // comparison must not see two values for it.
  std::vector<std::pair<int, const Drawable *>> keyed;
  keyed.reserve(m_drawables.size());
  for (const auto &[name, d] : m_drawables)
    keyed.emplace_back(d.draw_order, &d);
  // The map is unordered, so ties break on the name to keep the order deterministic.
  std::stable_sort(keyed.begin(), keyed.end(),
                   [](const auto &a, const auto &b)
                   {
                     if (a.first != b.first)
                       return a.first < b.first;
                     return a.second->name < b.second->name;
                   });
  m_draw_order_cache.clear();
  for (const auto &k : keyed)
    m_draw_order_cache.push_back(k.second);
}

/** The point on a Bezier curve at t (0.0 to 1.0) for the given control points. */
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

void Scene::updateWithBezier(const std::string &name,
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

void Scene::applyLuaGeometry()
{
  std::lock_guard<std::mutex> lock(m_lua_geometry_lock);

  // Points are screen 0-1: a unit frame, so NDC is (2x - 1, 1 - 2y).
  constexpr float kHalf = 0.5f;
  constexpr float kResize = 1.0f;

  // A new point set REPLACES the shape (an empty one leaves none). The line mesh only appends,
  // and these drawables are static, so clearDynamic() never empties them: clear here.
  if (m_lua_shape_dirty)
  {
    if (auto it = m_drawables.find(object::LuaShape); it != m_drawables.end() && it->second.mesh)
    {
      it->second.mesh->clear();
      if (!m_lua_shape_points.empty())
        updateGeometry(object::LuaShape, {m_lua_shape_points}, kHalf, kHalf, kResize, false);
      it->second.mesh->upload();
    }
    m_lua_shape_dirty = false;
  }

  if (m_lua_bezier_dirty)
  {
    if (auto it = m_drawables.find(object::LuaBezier); it != m_drawables.end() && it->second.mesh)
    {
      it->second.mesh->clear();
      if (!m_lua_bezier_points.empty())
        updateWithBezier(object::LuaBezier, m_lua_bezier_points, m_lua_bezier_resolution, kHalf,
                         kHalf, kResize);
      it->second.mesh->upload();
    }
    m_lua_bezier_dirty = false;
  }
}
