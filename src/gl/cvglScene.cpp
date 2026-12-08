#include "cvglScene.hpp"
#include "ParameterHelpers.hpp"
#include "Transform2D.hpp"
#include "StandardShaderSpecs.hpp"
#include "cvglContourGeometryExtractor.h"
#include "cvglLineObject.h"
#include "cvglStandardObject.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>

namespace
{
// The scene's address for `rest`: oscAddr("mix/a") is "/gl/mix/a". kOscRoot is the one place
// the root is written for addresses the scene composes or quotes.
std::string oscAddr(const std::string &rest)
{
  return std::string(cvglScene::kOscRoot) + "/" + rest;
}

std::string canonicalPath(const std::filesystem::path &p)
{
  std::error_code ec;
  const auto abs = std::filesystem::absolute(p, ec);
  const auto canon = std::filesystem::weakly_canonical(ec ? p : abs, ec);
  return (ec ? p : canon).string();
}

bool readTextFile(const std::string &path, std::string &out)
{
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  std::stringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

// A failed compile's GL log, indented under the line naming the file. An operation's line numbers
// are its file's own (the #line directive), so the log alone says where the error is.
void printShaderLog(const cvglShader &shader)
{
  std::istringstream lines(shader.log());
  for (std::string line; std::getline(lines, line);)
    std::cerr << "  " << line << std::endl;
}
} // namespace

bool cvglScene::init(const std::vector<std::string> &shader_paths, glm::ivec2 screen_size)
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
    m_screen = std::make_unique<cvglScreen>(screen_size.x, screen_size.y);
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
  m_flow_attrs = m_shader_specs.at(FlowShaderSpec::tag::Name)->createAttributes();
  m_mix_attrs = m_shader_specs.at(MixShaderSpec::tag::Name)->createAttributes();
  for (const char *name : {LumakeyShaderSpec::tag::Name, MotionShaderSpec::tag::Name,
                           MaskCombineShaderSpec::tag::Name})
    m_masks.push_back({name, name, m_shader_specs.at(name)->createAttributes(), nullptr});
  // 1x1 targets holding one value; also a complete texture for any sampler with nothing to read.
  auto makeConstant = [](GLenum internal_format, GLenum format, const unsigned char *value)
  {
    auto fb = std::make_unique<cvglFramebuffer>(1, 1, internal_format);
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
  m_quad = std::make_unique<cvglStandardObject>();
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

void cvglScene::uploadAllStatic()
{
  for (auto const &[name, d] : m_drawables)
  {
    if (d.is_static && d.mesh)
      d.mesh->upload();
  }
}

void cvglScene::render(float dt)
{
  applyShaderChanges();
  if (m_draw_order_dirty)
  {
    sortDrawables();
  }
  m_scene_time += dt;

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
    runFlowPass();
  else
    forgetFlow();
  const bool fresh = m_field_valid && m_scene_time - m_field_time <= 1.0;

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

void cvglScene::warnOnce(const std::string &key, const std::string &message)
{
  if (m_warned.insert(key).second)
    std::cerr << "\033[1;33m[cvglScene] " << message << "\033[0m" << std::endl;
}

GLuint cvglScene::getTexture(const std::string &name) const
{
  if (name == "screen")
    return m_screen ? m_screen->texture() : 0;
  if (name == "feedback")
    return m_loop_made && m_loop[m_loop_n] ? m_loop[m_loop_n]->getTexID() : 0;
  if (name == MixShaderSpec::tag::Name)
    return m_mix_made && m_mix ? m_mix->getTexID() : 0;
  for (const UserOperation &op : m_ops)
    if (op.name == name)
      return op.made && op.target ? op.target->getTexID() : 0;
  if (const auto it = m_targets.find(name); it != m_targets.end())
    return it->second.made && it->second.fb ? it->second.fb->getTexID() : 0;
  const MaskProducer *m = findMask(name);
  return m && m->made && m->target ? m->target->getTexID() : 0;
}

GLuint cvglScene::flowFieldTexture() const
{
  return m_flow ? m_flow->field().getTexID() : 0;
}

cvglScene::MaskProducer *cvglScene::findMask(const std::string &name)
{
  for (auto &m : m_masks)
    if (m.name == name)
      return &m;
  return nullptr;
}

const cvglScene::MaskProducer *cvglScene::findMask(const std::string &name) const
{
  for (const auto &m : m_masks)
    if (m.name == name)
      return &m;
  return nullptr;
}

cvglScene::Names cvglScene::names() const
{
  std::lock_guard<std::mutex> lock(m_names_lock);
  return m_names;
}

int cvglScene::maskIndex(const std::string &name) const
{
  for (size_t i = 0; i < m_masks.size(); ++i)
    if (m_masks[i].name == name)
      return int(i);
  return -1;
}

bool cvglScene::isOperation(const std::string &name) const
{
  return std::any_of(m_ops.begin(), m_ops.end(),
                     [&](const UserOperation &op) { return op.name == name; });
}

std::vector<cvglScene::ChainEntry>
cvglScene::parseChain(const std::string &chain,
                      std::vector<std::pair<std::string, std::string>> &warnings) const
{
  static constexpr int kMaxTargets = 8;
  std::vector<ChainEntry> entries;
  auto refuse = [&](const std::string &word, const std::string &why)
  {
    warnings.emplace_back(oscAddr("chain ") + word,
                          oscAddr("chain") + ": '" + word + "' " + why + "; ignored");
  };
  auto listed = [&](const std::string &word)
  {
    return std::any_of(entries.begin(), entries.end(),
                       [&](const ChainEntry &e) { return e.name == word; });
  };
  auto startsWith = [](const std::string &word, const char *prefix)
  { return word.compare(0, std::strlen(prefix), prefix) == 0; };

  int targets = 0;
  std::istringstream in(chain);
  std::string word;
  while (in >> word)
  {
    EntryKind kind = EntryKind::Target;
    bool is_operation = true;
    int op = -1;
    if (word == LumakeyShaderSpec::tag::Name)
      kind = EntryKind::Lumakey;
    else if (word == MaskCombineShaderSpec::tag::Name)
      kind = EntryKind::MaskCombine;
    else if (word == FeedbackShaderSpec::tag::Name)
      kind = EntryKind::Feedback;
    else if (word == MixShaderSpec::tag::Name)
      kind = EntryKind::Mix;
    else if (isOperation(word))
    {
      kind = EntryKind::User;
      for (size_t q = 0; q < m_ops.size(); ++q)
        if (m_ops[q].name == word)
          op = int(q);
    }
    else
      is_operation = false;

    if (is_operation)
    {
      if (listed(word))
        refuse(word, "is already listed");
      else
        entries.push_back({word, kind, op});
      continue;
    }
    if (word == "screen")
    {
      refuse(word, "is implicit and last");
      continue;
    }
    if (word == MotionShaderSpec::tag::Name || startsWith(word, "cv_") ||
        startsWith(word, "camera"))
    {
      refuse(word, "is reserved");
      continue;
    }
    const bool name =
        std::all_of(word.begin(), word.end(), [](char c)
                    { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
    if (!name)
      refuse(word, "is not a name ([a-z0-9_]+)");
    else if (listed(word))
      refuse(word, "is already listed");
    else if (targets >= kMaxTargets)
      refuse(word, "is past the limit of " + std::to_string(kMaxTargets) + " targets");
    else
    {
      entries.push_back({word, EntryKind::Target});
      ++targets;
    }
  }
  return entries;
}

// What a name is, read by something at a position: earlier-only, with the sources readable
// anywhere.
cvglScene::Lookup cvglScene::texLookup(const std::string &name, int position,
                                       const std::vector<ChainEntry> &chain) const
{
  Lookup r;
  if (name.empty())
    return r;
  if (name.compare(0, 3, "cv_") == 0 && m_cv_textures.count(name.substr(3)))
  {
    r.kind = Lookup::CvTex;
    return r;
  }
  if (name == "camera")
  {
    r.kind = Lookup::Camera;
    return r;
  }
  if (const int n = cameraIndex(name); n >= 0 && n < int(m_camera_slots.size()))
  {
    r.kind = Lookup::Camera;
    r.index = n;
    return r;
  }
  if (name == MotionShaderSpec::tag::Name)
  {
    r.kind = Lookup::Mask;
    r.index = maskIndex(name);
    return r;
  }
  for (size_t q = 0; q < chain.size(); ++q)
    if (chain[q].name == name)
    {
      r.kind = int(q) < position ? Lookup::Entry : Lookup::Refused;
      r.index = int(q);
      return r;
    }
  r.kind = (name == LumakeyShaderSpec::tag::Name || name == MaskCombineShaderSpec::tag::Name ||
            name == FeedbackShaderSpec::tag::Name || name == MixShaderSpec::tag::Name ||
            isOperation(name))
               ? Lookup::NotListed
               : Lookup::Unknown;
  return r;
}

cvglScene::Lookup cvglScene::maskLookup(const std::string &name, int position,
                                        const std::vector<ChainEntry> &chain) const
{
  Lookup r;
  if (name.empty())
    return r;
  const int i = maskIndex(name);
  if (i < 0)
  {
    r.kind = Lookup::Unknown;
    return r;
  }
  if (m_masks[i].shader == CvMaskShaderSpec::tag::Name ||
      m_masks[i].shader == MotionShaderSpec::tag::Name)
  {
    r.kind = Lookup::Mask;
    r.index = i;
    return r;
  }
  r.kind = Lookup::NotListed;
  for (size_t q = 0; q < chain.size(); ++q)
    if (chain[q].name == name)
    {
      r.kind = int(q) < position ? Lookup::Entry : Lookup::Refused;
      r.index = int(q);
    }
  return r;
}

int cvglScene::consumerIndex(const Drawable *d) const
{
  for (int k = 0; k < kConsumers; ++k)
    if (&consumerDrawable(k) == d)
      return k;
  return -1;
}

// The marking is one pass from the screen back to entry 0: every read points earlier, so by the
// time it reaches an entry all of that entry's readers have marked it.
cvglScene::Plan cvglScene::plan(const Names &nm) const
{
  Plan p;
  p.chain = parseChain(nm.chain, p.warnings);
  const int n = p.screen();
  p.runs.assign(n, false);
  p.sources.assign(m_masks.size(), false);
  int feedback_at = -1;
  for (int i = 0; i < n; ++i)
    if (p.chain[i].kind == EntryKind::Feedback)
      feedback_at = i;
  if (feedback_at >= 0)
    p.runs[feedback_at] = true;

  // Where each enabled drawable is drawn: the screen's position, or a listed target's.
  struct Drawn
  {
    const Drawable *d;
    std::vector<int> positions;
  };
  std::vector<Drawn> drawn;
  for (const auto &[name, d] : m_drawables)
  {
    if (!d.enabled)
      continue;
    const auto to = nm.to.find(name);
    std::istringstream words(to == nm.to.end() ? "screen" : to->second);
    Drawn dr{&d, {}};
    std::string word;
    while (words >> word)
    {
      int position = -1;
      if (word == "screen")
        position = n;
      else
        for (int q = 0; q < n; ++q)
          if (p.chain[q].kind == EntryKind::Target && p.chain[q].name == word)
            position = q;
      if (position < 0)
        p.warnings.emplace_back(oscAddr(d.osc_prefix + "/to " + word),
                                oscAddr(d.osc_prefix + "/to") + ": '" + word +
                                    "' is not a target in " + oscAddr("chain") +
                                    "; not drawn there");
      else if (std::find(dr.positions.begin(), dr.positions.end(), position) == dr.positions.end())
        dr.positions.push_back(position);
    }
    std::sort(dr.positions.begin(), dr.positions.end());
    drawn.push_back(std::move(dr));
  }

  bool motion = false;
  auto markTex = [&](const std::string &name, int position)
  {
    const Lookup l = texLookup(name, position, p.chain);
    switch (l.kind)
    {
    case Lookup::CvTex:
      p.cv_textures.insert(name.substr(3));
      break;
    case Lookup::Camera:
      if (l.index >= 0)
        p.cameras.insert(l.index);
      break;
    case Lookup::Mask:
      p.sources[l.index] = true;
      motion = true; // the only source mask a tex name reaches
      break;
    case Lookup::Entry:
      p.runs[l.index] = true;
      break;
    default:
      break;
    }
  };
  auto markMask = [&](const std::string &name, int position)
  {
    const Lookup l = maskLookup(name, position, p.chain);
    if (l.kind == Lookup::Mask)
    {
      p.sources[l.index] = true;
      if (m_masks[l.index].shader == CvMaskShaderSpec::tag::Name)
        p.cv_textures.insert(name.substr(3));
      else
        motion = true;
    }
    else if (l.kind == Lookup::Entry)
      p.runs[l.index] = true;
  };
  for (int position = n; position >= 0; --position)
  {
    if (position < n && !p.runs[position])
      continue;
    const EntryKind kind = position == n ? EntryKind::Target : p.chain[position].kind;
    switch (kind)
    {
    case EntryKind::Target:
      for (const Drawn &dr : drawn)
      {
        if (std::find(dr.positions.begin(), dr.positions.end(), position) == dr.positions.end())
          continue;
        const int k = consumerIndex(dr.d);
        if (k < 0)
          continue;
        markTex(nm.consumer(k), position);
        if (k < 4)
          markTex(nm.layer_mask[k], position);
      }
      break;
    case EntryKind::Lumakey:
      markTex(nm.lumakey_in, position);
      break;
    case EntryKind::MaskCombine:
      markMask(nm.combine_a, position);
      markMask(nm.combine_b, position);
      break;
    case EntryKind::Mix:
      markTex(nm.mix_a, position);
      markTex(nm.mix_b, position);
      markTex(nm.mix_mask, position);
      break;
    case EntryKind::User:
    {
      const UserOperation &op = m_ops[p.chain[position].op];
      if (!op.program || !op.desc)
      {
        p.warnings.emplace_back(oscAddr("chain ") + op.name + " not compiled",
                                oscAddr("chain") + ": '" + op.name +
                                    "' is not compiled; it makes nothing");
        break;
      }
      for (const IsfInput &in : op.desc->inputs)
        if (in.type == IsfType::Image)
        {
          const auto it = nm.op_images.find(op.name + "/" + in.name);
          if (it != nm.op_images.end())
            markTex(it->second, position);
        }
      break;
    }
    case EntryKind::Feedback:
      for (int q = 0; q < position; ++q)
        if (p.chain[q].kind == EntryKind::Target && p.chain[q].name == nm.feedback_in)
          p.runs[q] = true;
      markMask(nm.pregain, position);
      markMask(nm.fb, position);
      break;
    }
  }

  const auto *fb = static_cast<const FeedbackShaderSpec::Attributes *>(m_feedback_attrs.get());
  p.flow = (feedback_at >= 0 && fb->amt != 0.0f) || motion;

  // The positions each drawable is drawn into that run; one that names only targets none of which
  // runs is drawn nowhere.
  for (const Drawn &dr : drawn)
  {
    std::vector<int> running;
    bool names_target = false;
    for (int position : dr.positions)
    {
      if (position < n)
        names_target = true;
      if (position == n || p.runs[position])
        running.push_back(position);
    }
    if (names_target && running.empty())
    {
      std::string targets;
      for (int position : dr.positions)
        targets += (targets.empty() ? "" : ", ") + p.chain[position].name;
      p.warnings.emplace_back(oscAddr(dr.d->osc_prefix + "/to unread"),
                              dr.d->osc_prefix + ": drawn only into " + targets +
                                  ", which nothing reads");
    }
    if (!running.empty())
      p.into[dr.d] = std::move(running);
  }
  return p;
}

// Makes each listed target that does not exist yet, frees those no longer listed and the loop's
// pair when the loop is not listed.
void cvglScene::syncTargets(const Plan &plan)
{
  bool loop_listed = false, mix_listed = false;
  for (const ChainEntry &e : plan.chain)
  {
    if (e.kind == EntryKind::Feedback)
      loop_listed = true;
    if (e.kind == EntryKind::Mix)
      mix_listed = true;
    if (e.kind != EntryKind::Target || m_targets.count(e.name))
      continue;
    Target &t = m_targets[e.name];
    t.fb = std::make_unique<cvglFramebuffer>(m_screen_size.x, m_screen_size.y, GL_RGBA16F);
    t.fb->clear();
  }
  for (auto it = m_targets.begin(); it != m_targets.end();)
  {
    const bool listed = std::any_of(plan.chain.begin(), plan.chain.end(), [&](const ChainEntry &e)
                                    { return e.kind == EntryKind::Target && e.name == it->first; });
    it = listed ? std::next(it) : m_targets.erase(it);
  }
  if (!loop_listed)
    for (auto &buffer : m_loop)
      buffer.reset();
  if (!mix_listed)
    m_mix.reset();
  for (size_t i = 0; i < m_ops.size(); ++i)
  {
    const bool listed = std::any_of(plan.chain.begin(), plan.chain.end(), [&](const ChainEntry &e)
                                    { return e.kind == EntryKind::User && e.op == int(i); });
    if (!listed)
      m_ops[i].target.reset();
  }
}

// New content over the faded trails, into the buffer that is not last frame's.
void cvglScene::runLoopPass(const Names &nm, const Plan &plan, int position, float dt, bool fresh)
{
  if (!m_loop[0])
  {
    for (auto &buffer : m_loop)
    {
      buffer = std::make_unique<cvglFramebuffer>(m_screen_size.x, m_screen_size.y, GL_RGBA32F);
      buffer->clear();
    }
    m_field_valid = false; // an old field must not move the new trails
  }
  m_loop_n = 1 - m_loop_n;
  cvglFramebuffer &current = *m_loop[m_loop_n];
  cvglFramebuffer &previous = *m_loop[1 - m_loop_n];

  auto *attrs = static_cast<FeedbackShaderSpec::Attributes *>(m_feedback_attrs.get());
  attrs->field_map = m_analysis_to_screen ? m_analysis_to_screen->sampleMatrix() : glm::mat3(1.0f);
  attrs->field_bounds = m_analysis_to_screen ? visibleBounds(*m_analysis_to_screen, m_analysis_area)
                                             : glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
  attrs->vel_to_screen = m_vel_to_screen;
  attrs->k = FeedbackShaderSpec::computeK(attrs->decay, attrs->fb, dt);
  attrs->fb_mask_exp = dt > 0.0f ? 60.0f * dt : 0.0f;
  attrs->step = (m_analysis_to_screen && fresh) ? attrs->amt * dt : 0.0f;

  // What goes in: a listed target before the loop, once made this frame.
  GLuint in = m_no_color->getTexID();
  if (!nm.feedback_in.empty())
  {
    int q = -1;
    for (int i = 0; i < plan.screen(); ++i)
      if (plan.chain[i].kind == EntryKind::Target && plan.chain[i].name == nm.feedback_in)
        q = i;
    if (q < 0)
      warnOnce("/gl/feedback/in " + nm.feedback_in,
               "/gl/feedback/in: '" + nm.feedback_in +
                   "' is not a target in " + oscAddr("chain") + "; the loop takes in nothing");
    else if (q > position)
      warnOnce("/gl/feedback/in " + nm.feedback_in,
               "/gl/feedback/in: '" + nm.feedback_in +
                   "' is not made before feedback; the loop takes in nothing");
    else if (const Target &t = m_targets.at(nm.feedback_in); t.made && t.fb)
      in = t.fb->getTexID();
  }
  GLuint pregain = resolveMask(nm.pregain, "/gl/feedback/pregain/mask", plan, position, "feedback");
  GLuint fb = resolveMask(nm.fb, "/gl/feedback/fb/mask", plan, position, "feedback");

  cvglShader *shader = m_renderer->getShader(FeedbackShaderSpec::tag::Name);
  const auto &spec = m_shader_specs.at(FeedbackShaderSpec::tag::Name);
  current.bind();
  glDisable(GL_BLEND);
  shader->use();
  spec->setupUniforms(shader, attrs, RenderContext{});
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, in);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, previous.getTexID());
  // With no field the shader never reads unit 2 (step 0), but the driver checks every sampler
  // the program declares: texture 0 there is "unloadable" (macOS logs it).
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, m_flow ? m_flow->field().getTexID() : m_absent_mask->getTexID());
  glActiveTexture(GL_TEXTURE3);
  glBindTexture(GL_TEXTURE_2D, pregain ? pregain : m_absent_mask->getTexID());
  glActiveTexture(GL_TEXTURE4);
  glBindTexture(GL_TEXTURE_2D, fb ? fb : m_absent_mask->getTexID());
  m_quad->draw(GL_TRIANGLES);
  glActiveTexture(GL_TEXTURE0);
  m_loop_made = true;
}

// GLSL mix(a, b, w) of two texes into m_mix, at the screen's size; every pixel is written.
void cvglScene::runMixPass(const Names &nm, const Plan &plan, int position)
{
  const int w = m_screen_size.x, h = m_screen_size.y;
  if (!m_mix)
    m_mix = std::make_unique<cvglFramebuffer>(w, h, GL_RGBA16F);

  auto *attrs = static_cast<MixShaderSpec::Attributes *>(m_mix_attrs.get());
  const TexRef a = resolveTex(nm.mix_a, "/gl/mix/a", plan, position, "mix", false);
  const TexRef b = resolveTex(nm.mix_b, "/gl/mix/b", plan, position, "mix", false);
  attrs->a_channels = a.channels;
  attrs->a_map = a.map;
  attrs->a_bounds = a.bounds;
  attrs->a_premultiplied = a.premultiplied ? 1 : 0;
  attrs->b_channels = b.channels;
  attrs->b_map = b.map;
  attrs->b_bounds = b.bounds;
  attrs->b_premultiplied = b.premultiplied ? 1 : 0;
  TexRef mask;
  attrs->mask_channels = -1;
  if (!nm.mix_mask.empty())
  {
    mask = resolveTex(nm.mix_mask, "/gl/mix/amount/mask", plan, position, "mix", false);
    attrs->mask_channels = mask.channels;
    attrs->mask_map = mask.map;
    attrs->mask_bounds = mask.bounds;
  }

  m_mix->bind();
  glDisable(GL_BLEND); // bind() turns it on
  cvglShader *shader = m_renderer->getShader(MixShaderSpec::tag::Name);
  shader->use();
  m_shader_specs.at(MixShaderSpec::tag::Name)->setupUniforms(shader, attrs, RenderContext{});
  // Every sampler needs a complete texture, used or not.
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, a.channels > 0 ? a.id : m_no_color->getTexID());
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, b.channels > 0 ? b.id : m_no_color->getTexID());
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, attrs->mask_channels > 0 ? mask.id : m_absent_mask->getTexID());
  m_quad->draw(GL_TRIANGLES);
  glActiveTexture(GL_TEXTURE0);
  m_mix_made = true;
}

// An operation's shader over the screen into its target; every pixel is written. Its image inputs
// are units 0..k-1 in file order, the units after them hold no data.
void cvglScene::runUserPass(UserOperation &op, const Names &nm, const Plan &plan, int position,
                            float dt)
{
  if (!op.program || !op.desc)
    return;
  const int w = m_screen_size.x, h = m_screen_size.y;
  if (!op.target)
    op.target = std::make_unique<cvglFramebuffer>(w, h, GL_RGBA16F);

  constexpr int kUnits = 8;
  TexRef images[kUnits];
  int count = 0;
  for (const IsfInput &in : op.desc->inputs)
  {
    if (in.type != IsfType::Image)
      continue;
    const auto it = nm.op_images.find(op.name + "/" + in.name);
    const TexRef r = resolveTex(it == nm.op_images.end() ? "" : it->second,
                                oscAddr(op.name + "/" + in.name), plan, position, op.name, false);
    images[count++] = r;
  }

  op.target->bind();
  glDisable(GL_BLEND); // bind() turns it on
  cvglShader &shader = *op.program;
  shader.use();
  for (int k = 0; k < kUnits; ++k)
  {
    const std::string n = std::to_string(k);
    shader.setInt("_isf_tex" + n, k);
    shader.setInt("_isf_ch" + n, images[k].channels);
    shader.setMat3("_isf_map" + n, images[k].map);
    shader.setVec4("_isf_bnd" + n, images[k].bounds);
    shader.setInt("_isf_pm" + n, images[k].premultiplied ? 1 : 0);
    // Every sampler needs a complete texture, used or not.
    glActiveTexture(GL_TEXTURE0 + k);
    glBindTexture(GL_TEXTURE_2D,
                  images[k].channels > 0 ? images[k].id : m_no_color->getTexID());
  }
  shader.setMat4(common_uniform::TransformMatrix, glm::mat4(1.0f));
  shader.setVec2("RENDERSIZE", glm::vec2(float(w), float(h)));
  shader.setFloat("TIME", float(m_scene_time));
  shader.setFloat("TIMEDELTA", dt);
  shader.setInt("FRAMEINDEX", int(m_frame_index));
  for (const IsfInput &in : op.desc->inputs)
  {
    const auto it = op.values.find(in.name);
    if (in.type == IsfType::Image || it == op.values.end())
      continue;
    const UserValue &val = it->second;
    switch (in.type)
    {
    case IsfType::Float:
      shader.setFloat(in.name, val.v.x);
      break;
    case IsfType::Bool:
      shader.setBool(in.name, val.i != 0);
      break;
    case IsfType::Long:
      shader.setInt(in.name, val.i);
      break;
    case IsfType::Color:
      shader.setVec4(in.name, val.v);
      break;
    case IsfType::Point2D:
      shader.setVec2(in.name, val.v.x, val.v.y);
      break;
    case IsfType::Image:
      break;
    }
  }
  m_quad->draw(GL_TRIANGLES);
  glActiveTexture(GL_TEXTURE0);
  op.made = true;
}

GLuint cvglScene::resolveMask(const std::string &name, const std::string &address, const Plan &plan,
                              int position, const std::string &reader)
{
  const Lookup l = maskLookup(name, position, plan.chain);
  auto warn = [&](const std::string &why)
  { warnOnce(address + " " + name, address + ": " + why + "; acting as no mask"); };
  const MaskProducer *m = nullptr;
  switch (l.kind)
  {
  case Lookup::Mask:
    m = &m_masks[l.index];
    break;
  case Lookup::Entry:
    m = findMask(plan.chain[l.index].name);
    break;
  case Lookup::Refused:
    warn("'" + name + "' is not made before " + reader);
    break;
  case Lookup::NotListed:
    warn("'" + name + "' is not in " + oscAddr("chain"));
    break;
  case Lookup::Unknown:
  {
    std::string known;
    for (const auto &mask : m_masks)
      known += (known.empty() ? "" : ", ") + mask.name;
    warn("no mask named '" + name + "' (known: " + known + ")");
    break;
  }
  default:
    break;
  }
  return m && m->made && m->target ? m->target->getTexID() : 0;
}

// Draws one mask into its target, at the screen's size.
void cvglScene::runMaskPass(MaskProducer &mask, const Names &nm, const Plan &plan, int position,
                            bool fresh)
{
  mask.made = true; // also when it only clears to no data
  const int w = m_screen_size.x, h = m_screen_size.y;
  if (!mask.target)
    mask.target = std::make_unique<cvglFramebuffer>(w, h, GL_RG8);

  const bool cv = mask.shader == CvMaskShaderSpec::tag::Name;
  const CvTexSlot *cv_slot = cv ? &m_cv_textures.at(mask.name.substr(3)) : nullptr;
  if (cv && (!m_analysis_to_screen || cv_slot->channels == 0 || !cv_slot->texture))
  {
    mask.target->clear(); // no data anywhere
    return;
  }

  const bool motion = mask.shader == MotionShaderSpec::tag::Name;
  if (motion && !m_analysis_to_screen)
  {
    mask.target->clear(); // no data anywhere
    return;
  }

  GLuint input = 0, second = 0;
  if (motion)
  {
    auto *ma = static_cast<MotionShaderSpec::Attributes *>(mask.attrs.get());
    ma->field_map = m_analysis_to_screen->sampleMatrix();
    ma->field_bounds = visibleBounds(*m_analysis_to_screen, m_analysis_area);
    ma->aspect = m_flow ? float(m_flow->width()) / float(m_flow->height()) : 1.0f;
    ma->fresh = fresh ? 1.0f : 0.0f;
    // A stale or missing field is never read, but the sampler needs a complete texture.
    input = m_flow ? m_flow->field().getTexID() : m_absent_mask->getTexID();
  }
  else if (cv)
  {
    auto *ca = static_cast<CvMaskShaderSpec::Attributes *>(mask.attrs.get());
    ca->map = m_analysis_to_screen->sampleMatrix();
    ca->bounds = visibleBounds(*m_analysis_to_screen, m_analysis_area);
    ca->channels = cv_slot->channels;
    input = cv_slot->texture->getTexID();
  }
  else if (mask.shader == LumakeyShaderSpec::tag::Name)
  {
    // Any tex, read where lumakey stands; one with no data leaves no data anywhere.
    const TexRef r = resolveTex(nm.lumakey_in, "/gl/lumakey/in", plan, position, "lumakey", false);
    if (r.channels == 0)
    {
      mask.target->clear();
      return;
    }
    auto *la = static_cast<LumakeyShaderSpec::Attributes *>(mask.attrs.get());
    la->in_channels = r.channels;
    la->in_map = r.map;
    la->in_bounds = r.bounds;
    la->in_premultiplied = r.premultiplied ? 1 : 0;
    input = r.id;
  }
  else if (mask.shader == MaskCombineShaderSpec::tag::Name)
  {
    // Two masks, by earlier-only at this position; one that is not there is no data.
    const GLuint a =
        resolveMask(nm.combine_a, "/gl/mask_combine/a", plan, position, "mask_combine");
    const GLuint b =
        resolveMask(nm.combine_b, "/gl/mask_combine/b", plan, position, "mask_combine");
    input = a ? a : m_absent_mask->getTexID();
    second = b ? b : m_absent_mask->getTexID();
  }

  cvglShader *shader = m_renderer->getShader(mask.shader);
  mask.target->bind();
  glDisable(GL_BLEND); // bind() turns it on
  shader->use();
  m_shader_specs.at(mask.shader)->setupUniforms(shader, mask.attrs.get(), RenderContext{});
  if (second)
  {
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, second);
  }
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, input);
  m_quad->draw(GL_TRIANGLES);
}

bool cvglScene::flowInUse() const
{
  return plan(names()).flow;
}

// Frames and field both: a later pair must not span frames flow did not see.
void cvglScene::forgetFlow()
{
  if (m_flow)
    m_flow->forget();
  m_flow_pending = false;
  m_field_valid = false;
}

void cvglScene::newCameraFrame(const cv::UMat &frame, double captureSeconds)
{
  auto *fl = static_cast<FlowShaderSpec::Attributes *>(m_flow_attrs.get());
  const bool inUse = flowInUse() && !frame.empty();
  if (!inUse)
  {
    forgetFlow();
    return;
  }

  // Flow size: height capped at the frame's own, width to its aspect.
  const int fh = std::max(1, std::min(fl->height, frame.rows));
  const int fw = std::max(1, int(std::lround(double(frame.cols) * fh / frame.rows)));
  if (!m_flow || m_flow->width() != fw || m_flow->height() != fh)
  {
    m_flow = std::make_unique<cvglFlowTargets>(fw, fh); // forgets the pair and the field
    m_field_valid = false;
  }

  // Resize first (fewer pixels to convert), then to grey. Rows stay unflipped.
  cv::Mat grey;
  {
    cv::UMat small;
    const cv::UMat *src = &frame;
    if (frame.cols != fw || frame.rows != fh)
    {
      cv::resize(frame, small, cv::Size(fw, fh), 0, 0, cv::INTER_AREA);
      src = &small;
    }
    cv::Mat m = src->getMat(cv::ACCESS_READ);
    if (m.channels() == 3)
      cv::cvtColor(m, grey, cv::COLOR_BGR2GRAY);
    else if (m.channels() == 4)
      cv::cvtColor(m, grey, cv::COLOR_BGRA2GRAY);
    else
      grey = m.clone();
  }
  if (grey.type() != CV_8UC1 || !grey.isContinuous())
  {
    forgetFlow();
    return;
  }

  m_flow->swap(); // textures travel with their times and valid flags
  m_flow->upload(grey.ptr());
  m_flow->cur().time = captureSeconds;
  m_flow->cur().valid = true;
  m_flow->cur().grey = grey; // fresh allocation above, not aliased
  m_flow_pending = true;
}

// Consumes a pending frame: a field from it and the one before, when both are there and close
// enough in time.
void cvglScene::runFlowPass()
{
  if (!m_flow_pending)
    return;
  m_flow_pending = false;
  auto &cur = m_flow->cur();
  auto &prev = m_flow->prev();
  const double interval = cur.time - prev.time;
  if (!cur.valid || !prev.valid || !(interval > 0.0) || interval > 1.0)
    return;

  auto *fl = static_cast<FlowShaderSpec::Attributes *>(m_flow_attrs.get());
  fl->interval = float(interval);

  if (fl->method == 2)
  {
    if (m_dis.empty())
      m_dis = cv::DISOpticalFlow::create(cv::DISOpticalFlow::PRESET_ULTRAFAST);
    // A fresh Mat each call: a non-empty one of the right size would be taken as initial flow.
    cv::Mat flow;
    m_dis->calc(prev.grey, cur.grey, flow); // CV_32FC2, pixels between the frames, +y down
    const int w = m_flow->width(), h = m_flow->height();
    // Field units: camera texcoords per second.
    cv::multiply(flow, cv::Scalar(1.0 / (w * interval), 1.0 / (h * interval)), flow);
    if (flow.type() != CV_32FC2 || flow.cols != w || flow.rows != h || !flow.isContinuous())
      return;
    GLint align = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_flow->field().getTexID());
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RG, GL_FLOAT, flow.ptr());
    glBindTexture(GL_TEXTURE_2D, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    m_field_valid = true;
    m_field_time = m_scene_time;
    return;
  }

  cvglShader *shader = m_renderer->getShader(FlowShaderSpec::tag::Name);
  m_flow->field().bind();
  glDisable(GL_BLEND); // the next target's bind() turns it back on
  shader->use();
  m_shader_specs.at(FlowShaderSpec::tag::Name)->setupUniforms(shader, fl, RenderContext{});
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, prev.tex);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, cur.tex);
  m_quad->draw(GL_TRIANGLES);
  glActiveTexture(GL_TEXTURE0);
  m_field_valid = true;
  m_field_time = m_scene_time;
}

void cvglScene::defineShaderSpecs()
{
  // Create and store the blueprint for each shader program.
  m_shader_specs[SolidShaderSpec::tag::Name] = std::make_unique<SolidShaderSpec>();
  m_shader_specs[ScreenShaderSpec::tag::Name] = std::make_unique<ScreenShaderSpec>();
  m_shader_specs[LineExtrudeShaderSpec::tag::Name] = std::make_unique<LineExtrudeShaderSpec>();
  m_shader_specs[FillShaderSpec::tag::Name] = std::make_unique<FillShaderSpec>();
  m_shader_specs[FeedbackShaderSpec::tag::Name] = std::make_unique<FeedbackShaderSpec>();
  m_shader_specs[FlowShaderSpec::tag::Name] = std::make_unique<FlowShaderSpec>();
  m_shader_specs[LumakeyShaderSpec::tag::Name] = std::make_unique<LumakeyShaderSpec>();
  m_shader_specs[MixShaderSpec::tag::Name] = std::make_unique<MixShaderSpec>();
  m_shader_specs[MotionShaderSpec::tag::Name] = std::make_unique<MotionShaderSpec>();
  m_shader_specs[CvMaskShaderSpec::tag::Name] = std::make_unique<CvMaskShaderSpec>();
  m_shader_specs[MaskCombineShaderSpec::tag::Name] = std::make_unique<MaskCombineShaderSpec>();
}

std::string cvglScene::resolveShaderFile(const std::string &rel)
{
  const auto cached = m_resolved.find(rel);
  if (cached != m_resolved.end())
    return cached->second;
  std::string found;
  for (const auto &folder : m_shader_paths)
  {
    const std::filesystem::path candidate = std::filesystem::path(folder) / rel;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(candidate, ec))
      continue;
    if (found.empty())
      found = canonicalPath(candidate);
    else
    {
      std::cout << "[cvglScene] shader '" << rel << "' is in both " << found << " and "
                << canonicalPath(candidate) << "; using " << found << std::endl;
      break;
    }
  }
  m_resolved[rel] = found;
  return found;
}

void cvglScene::reportMissingShaderFile(const std::string &rel, const std::string &what) const
{
  std::cerr << "FATAL: built-in shader file '" << rel << "' (" << what
            << ") not found in any shader folder; searched, in order:";
  for (const auto &folder : m_shader_paths)
    std::cerr << " " << folder;
  std::cerr << std::endl;
}

bool cvglScene::loadShaders()
{
  m_shaders.clear();
  m_builtin_files.clear();

  for (const auto &[name, spec] : m_shader_specs)
  {
    const std::string vRel = spec->vertexFile();
    const std::string fRel = spec->fragmentFile();
    const std::string vPath = resolveShaderFile(vRel);
    const std::string fPath = resolveShaderFile(fRel);
    for (const auto &[rel, path] : {std::pair{vRel, vPath}, std::pair{fRel, fPath}})
    {
      if (!path.empty())
        continue;
      reportMissingShaderFile(rel, name);
      return false;
    }

    std::string vSrc, fSrc;
    if (!readTextFile(vPath, vSrc) || !readTextFile(fPath, fSrc))
    {
      std::cerr << "FATAL: cannot read shader '" << name << "': " << vPath << ", " << fPath
                << std::endl;
      return false;
    }

    auto shader = std::make_unique<cvglShader>(vSrc, fSrc, true);
    if (!shader->getProgram())
    {
      std::cerr << "FATAL: shader '" << name << "' failed to compile: " << vPath << ", " << fPath
                << std::endl;
      printShaderLog(*shader);
      return false;
    }
    m_builtin_files[name] = {vPath, fPath};
    m_shaders[name] = std::move(shader);
  }

  std::cout << "All shaders loaded successfully." << std::endl;
  return true;
}

namespace
{
// The segment directly after the root: "/gl/mix/amount" -> "mix". "" if the address is not
// under the root.
std::string segmentAfterRoot(const std::string &address)
{
  const std::string root = oscAddr("");
  if (address.compare(0, root.size(), root) != 0)
    return "";
  return address.substr(root.size(), address.find('/', root.size()) - root.size());
}

bool nameFits(const std::string &stem)
{
  return !stem.empty() && std::all_of(stem.begin(), stem.end(), [](char c)
                                      { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}

// Not an operation's name: a /chain word, the source and screen names, and the default target.
bool reservedName(const std::string &stem)
{
  static const char *const words[] = {"lumakey", "mask_combine", "feedback", "mix",
                                      "screen",  "motion",       "input"};
  return std::any_of(std::begin(words), std::end(words),
                     [&](const char *w) { return stem == w; }) ||
         stem.compare(0, 3, "cv_") == 0 || stem.compare(0, 6, "camera") == 0;
}

// Header line numbers in a compile log are the file's own: measured by test_gl_ops 13.
constexpr int kIsfLineAdjust = 0;
} // namespace

void cvglScene::loadOperations()
{
  std::set<std::string> owned;
  for (const Parameter &p : builtInParameters())
    owned.insert(segmentAfterRoot(p.address));

  std::string vertexSource;
  if (!readTextFile(resolveShaderFile("engine/basic_vertex.vs"), vertexSource))
  {
    std::cerr << "[cvglScene] cannot read engine/basic_vertex.vs; no operation is loaded"
              << std::endl;
    return;
  }

  std::map<std::string, std::string> claimed; // name -> the file that has it
  for (const std::string &folder : m_shader_paths)
  {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end;
         it.increment(ec))
    {
      std::error_code fec;
      if (it->is_regular_file(fec) && it->path().extension() == ".fs")
        files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());

    for (const std::filesystem::path &file : files)
    {
      const std::string path = canonicalPath(file);
      const std::string name = file.stem().string();
      auto refuse = [&](const std::string &why)
      { std::cerr << "[cvglScene] " << path << ": " << why << "; not loaded" << std::endl; };

      if (!nameFits(name))
      {
        refuse("'" + name + "' is not a name ([a-z0-9_]+)");
        continue;
      }
      if (reservedName(name))
      {
        refuse("'" + name + "' is reserved");
        continue;
      }
      if (owned.count(name))
      {
        refuse("'" + name + "' is another subsystem's address");
        continue;
      }
      if (const auto c = claimed.find(name); c != claimed.end())
      {
        std::cout << "[cvglScene] operation '" << name << "' is in both " << c->second << " and "
                  << path << "; using " << c->second << std::endl;
        continue;
      }
      std::string text;
      if (!readTextFile(path, text))
      {
        refuse("cannot read it");
        continue;
      }
      if (!hasIsfHeader(text))
      {
        refuse("not an operation: no ISF header");
        continue;
      }

      claimed[name] = path;
      UserOperation op;
      op.name = name;
      op.path = path;
      IsfDesc desc;
      std::string error;
      if (!parseIsf(text, desc, error))
      {
        std::cerr << "[cvglScene] " << path << ": " << error << std::endl;
        m_ops.push_back(std::move(op));
        continue;
      }
      for (const IsfInput &in : desc.inputs)
      {
        if (in.type == IsfType::Image)
          continue;
        UserValue &v = op.values[in.name];
        const auto first = [](const std::optional<std::vector<double>> &d, size_t i)
        { return float((*d)[i]); };
        switch (in.type)
        {
        case IsfType::Float:
          v.v.x = in.def ? first(in.def, 0) : (in.min ? first(in.min, 0) : 0.0f);
          break;
        case IsfType::Bool:
          v.i = in.def && (*in.def)[0] != 0.0 ? 1 : 0;
          break;
        case IsfType::Long:
          v.i = in.def ? int((*in.def)[0]) : (in.min ? int((*in.min)[0]) : 0);
          break;
        case IsfType::Color:
          v.v = in.def ? glm::vec4(first(in.def, 0), first(in.def, 1), first(in.def, 2),
                                   first(in.def, 3))
                       : glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
          break;
        case IsfType::Point2D:
          v.v = in.def ? glm::vec4(first(in.def, 0), first(in.def, 1), 0.0f, 0.0f)
                       : glm::vec4(0.0f);
          break;
        case IsfType::Image:
          break;
        }
      }
      auto program = std::make_unique<cvglShader>(
          vertexSource, assembleSource(desc, text, m_prelude, kIsfLineAdjust), true);
      if (program->getProgram())
        op.program = std::move(program);
      else
      {
        std::cerr << "[cvglScene] " << path << ": failed to compile" << std::endl;
        printShaderLog(*program);
      }
      op.desc = std::move(desc);
      m_ops.push_back(std::move(op));
    }
  }
  if (!m_ops.empty())
    std::cout << "[cvglScene] " << m_ops.size() << " user operation(s) loaded" << std::endl;
}

cvglScene::~cvglScene()
{
  // The watcher's thread calls into this scene: stop it before anything else goes.
  m_shader_watcher.reset();
}

void cvglScene::ShaderFileListener::handleFileAction(efsw::WatchID, const std::string &dir,
                                                     const std::string &filename,
                                                     efsw::Action action, std::string)
{
  if (action != efsw::Actions::Add && action != efsw::Actions::Modified &&
      action != efsw::Actions::Moved)
    return;
  m_scene->shaderFileChanged((std::filesystem::path(dir) / filename).string());
}

void cvglScene::watchShaders()
{
  m_shader_listener = std::make_unique<ShaderFileListener>(this);
  m_shader_watcher = std::make_unique<efsw::FileWatcher>();
  for (const std::string &folder : m_shader_paths)
  {
    if (m_shader_watcher->addWatch(folder, m_shader_listener.get(), true) < 0)
      std::cerr << "[cvglScene] cannot watch shader folder " << folder << std::endl;
  }
  m_shader_watcher->watch();
}

void cvglScene::shaderFileChanged(const std::string &path)
{
  std::lock_guard<std::mutex> lock(m_reload_lock);
  m_changed_files.insert(path);
}

void cvglScene::reloadBuiltIn(const std::string &name)
{
  const auto files = m_builtin_files.find(name);
  if (files == m_builtin_files.end())
    return;
  std::string vSrc, fSrc;
  if (!readTextFile(files->second.first, vSrc) || !readTextFile(files->second.second, fSrc))
  {
    std::cerr << "[cvglScene] " << name << ": cannot read " << files->second.first << " or "
              << files->second.second << "; old program kept" << std::endl;
    return;
  }
  auto shader = std::make_unique<cvglShader>(vSrc, fSrc, true);
  if (!shader->getProgram())
  {
    std::cerr << "[cvglScene] " << name << ": " << files->second.first << ", "
              << files->second.second << " failed to compile; old program kept" << std::endl;
    printShaderLog(*shader);
    return;
  }
  m_renderer->registerShader(name, std::move(shader));
  std::cout << "[cvglScene] " << name << ": reloaded" << std::endl;
}

void cvglScene::reloadOperation(UserOperation &op)
{
  std::string text;
  if (!readTextFile(op.path, text))
  {
    std::cerr << "[cvglScene] " << op.path << ": cannot read it; old program kept" << std::endl;
    return;
  }
  IsfDesc desc;
  std::string error;
  if (!parseIsf(text, desc, error))
  {
    std::cerr << "[cvglScene] " << op.path << ": " << error << "; old program kept" << std::endl;
    return;
  }

  using Pair = std::pair<std::string, int>;
  std::set<Pair> now, before;
  for (const IsfInput &in : desc.inputs)
    now.insert({in.name, int(in.type)});
  if (op.desc)
    for (const IsfInput &in : op.desc->inputs)
      before.insert({in.name, int(in.type)});
  if (now != before)
  {
    std::cerr << "[cvglScene] " << op.name << ": inputs changed: restart to apply (" << op.path
              << ")" << std::endl;
    return;
  }

  std::string vertexSource;
  if (!readTextFile(resolveShaderFile("engine/basic_vertex.vs"), vertexSource))
  {
    std::cerr << "[cvglScene] " << op.path << ": cannot read engine/basic_vertex.vs" << std::endl;
    return;
  }
  auto program = std::make_unique<cvglShader>(
      vertexSource, assembleSource(desc, text, m_prelude, kIsfLineAdjust), true);
  if (!program->getProgram())
  {
    std::cerr << "[cvglScene] " << op.path << ": failed to compile; old program kept"
              << std::endl;
    printShaderLog(*program);
    return;
  }

  bool metaChanged = false;
  if (op.desc)
    for (const IsfInput &a : desc.inputs)
      for (const IsfInput &b : op.desc->inputs)
        if (a.name == b.name && (a.label != b.label || a.def != b.def || a.min != b.min ||
                                 a.max != b.max))
          metaChanged = true;
  op.program = std::move(program);
  op.desc = std::move(desc);
  std::cout << "[cvglScene] " << op.name << ": reloaded" << std::endl;
  if (metaChanged)
    std::cout << "[cvglScene] " << op.name
              << ": ranges, defaults or labels changed: they apply at restart" << std::endl;
}

void cvglScene::applyShaderChanges()
{
  std::set<std::string> changed;
  {
    std::lock_guard<std::mutex> lock(m_reload_lock);
    changed.swap(m_changed_files);
  }
  if (changed.empty())
    return;

  std::set<std::string> paths;
  for (const std::string &raw : changed)
    paths.insert(canonicalPath(raw));
  std::vector<std::string> folders;
  for (const std::string &folder : m_shader_paths)
    folders.push_back(canonicalPath(folder));

  const bool preludeChanged = paths.count(m_prelude_path) > 0;
  if (preludeChanged && !readTextFile(m_prelude_path, m_prelude))
    std::cerr << "[cvglScene] cannot read the ISF prelude: " << m_prelude_path << std::endl;

  std::set<std::string> done; // operations recompiled in this batch
  for (const std::string &path : paths)
  {
    bool handled = false;
    for (const auto &[name, files] : m_builtin_files)
      if (path == files.first || path == files.second)
      {
        reloadBuiltIn(name);
        handled = true;
      }
    if (handled || path == m_prelude_path)
      continue;
    for (UserOperation &op : m_ops)
      if (op.path == path)
      {
        reloadOperation(op);
        done.insert(op.name);
        handled = true;
      }
    if (handled)
      continue;

    const std::filesystem::path fp(path);
    if (fp.extension() != ".fs" ||
        std::find(folders.begin(), folders.end(), fp.parent_path().string()) == folders.end())
      continue;
    const std::string stem = fp.stem().string();
    if (std::any_of(m_ops.begin(), m_ops.end(),
                    [&](const UserOperation &op) { return op.name == stem; }))
      continue;
    if (m_told_new.insert(path).second)
      std::cout << "[cvglScene] " << path << ": new shader: restart to load" << std::endl;
  }

  if (preludeChanged)
    for (UserOperation &op : m_ops)
      if (op.desc && !done.count(op.name))
        reloadOperation(op);
}

void cvglScene::registerDrawable(const DrawableConfig &config)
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
    std::cerr << "[cvglScene] drawable '" << config.name << "' names unknown shader '"
              << config.shader << "'" << std::endl;
    d.mesh = std::make_unique<cvglStandardObject>();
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

void cvglScene::setEnabled(const std::string &name, bool is_enabled)
{
  if (m_drawables.count(name))
    m_drawables[name].enabled = is_enabled;
}

void cvglScene::setCvTexNames(std::vector<std::string> names)
{
  m_cv_tex_names = std::move(names);
  for (const auto &n : m_cv_tex_names)
    m_cv_textures[n]; // slot made here; its texture on first upload
  // One mask per name, ahead of the GL producers: it reads no mask, and any later one may read it.
  auto isCv = [](const MaskProducer &m) { return m.name.compare(0, 3, "cv_") == 0; };
  m_masks.erase(std::remove_if(m_masks.begin(), m_masks.end(), isCv), m_masks.end());
  const ShaderSpec &spec = *m_shader_specs.at(CvMaskShaderSpec::tag::Name);
  std::vector<MaskProducer> cv;
  for (const auto &n : m_cv_tex_names)
    cv.push_back({"cv_" + n, CvMaskShaderSpec::tag::Name, spec.createAttributes(), nullptr});
  m_masks.insert(m_masks.begin(), std::make_move_iterator(cv.begin()),
                 std::make_move_iterator(cv.end()));
}

void cvglScene::setCvTextures(const CvTexMap &textures)
{
  GLint align = 4;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1); // rows are tightly packed, whatever the width
  for (auto &[name, slot] : m_cv_textures)
  {
    slot.channels = 0;
    auto it = textures.find(name);
    if (it == textures.end() || it->second.empty())
      continue;
    const int ch = it->second.channels();
    if (ch != 1 && ch != 3)
      continue;
    if (!slot.texture)
      slot.texture = std::make_unique<cvglTexture>();
    cv::Mat m = it->second.getMat(cv::ACCESS_READ);
    if (ch == 1)
      slot.texture->setTextureBW(m);
    else
      slot.texture->setTexture(m);
    slot.channels = ch;
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, align);
}

std::set<std::string> cvglScene::cvTexturesInUse() const
{
  return plan(names()).cv_textures;
}

void cvglScene::setCameraCount(int n)
{
  m_camera_slots.clear();
  m_camera_slots.resize(std::max(n, 0));
  std::lock_guard<std::mutex> lock(m_placement_lock);
  m_placements.assign(m_camera_slots.size(), Placement{});
}

void cvglScene::setAnalysisCamera(int camera_id, glm::ivec2 size)
{
  m_analysis_camera = camera_id;
  m_analysis_size = size;
}

cvglScene::Placement cvglScene::placementOf(int camera_id) const
{
  std::lock_guard<std::mutex> lock(m_placement_lock);
  return camera_id >= 0 && camera_id < int(m_placements.size()) ? m_placements[camera_id]
                                                                : Placement{};
}

int cvglScene::cameraIndex(const std::string &name)
{
  static const std::string prefix = "camera_";
  if (name.compare(0, prefix.size(), prefix) != 0)
    return -1;
  const std::string rest = name.substr(prefix.size());
  if (rest.empty() || rest.size() > 6 || (rest.size() > 1 && rest[0] == '0'))
    return -1;
  for (char c : rest)
    if (c < '0' || c > '9')
      return -1;
  return std::stoi(rest);
}

void cvglScene::uploadSlot(CameraSlot &slot, const cv::Mat &frame)
{
  slot.channels = 0;
  slot.size = glm::ivec2(0);
  const int ch = frame.channels();
  if (frame.empty() || frame.depth() != CV_8U || (ch != 1 && ch != 3))
    return;
  const cv::Mat m = frame.isContinuous() ? frame : frame.clone();
  GLint align = 4;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1); // rows are tightly packed, whatever the width
  if (!slot.texture)
    slot.texture = std::make_unique<cvglTexture>();
  if (ch == 1)
    slot.texture->setTextureBW(m);
  else
    slot.texture->setTexture(m);
  slot.channels = ch;
  slot.size = glm::ivec2(m.cols, m.rows);
  glPixelStorei(GL_UNPACK_ALIGNMENT, align);
}

void cvglScene::setAnalysisFrame(const cv::Mat &frame)
{
  uploadSlot(m_display_slot, frame);
  if (m_display_slot.texture)
    m_drawables.at(object::Frame).external_texture = m_display_slot.texture->getTexID();
}

void cvglScene::setCameraFrame(int id, const cv::Mat &frame)
{
  if (id >= 0 && id < int(m_camera_slots.size()))
    uploadSlot(m_camera_slots[id], frame);
}

std::set<int> cvglScene::camerasInUse() const
{
  return plan(names()).cameras;
}

Drawable &cvglScene::consumerDrawable(int k)
{
  return m_drawables.at(k < 4 ? object::Layer[k]
                              : (k == 4 ? object::AutoContour : object::AutoHullFilled));
}

const Drawable &cvglScene::consumerDrawable(int k) const
{
  return m_drawables.at(k < 4 ? object::Layer[k]
                              : (k == 4 ? object::AutoContour : object::AutoHullFilled));
}

std::string cvglScene::consumerAddress(int k)
{
  if (k < 4)
    return "/gl/layer/" + std::to_string(k + 1) + "/tex";
  return k == 4 ? "/gl/contour/tex" : "/gl/hull/filled/tex";
}

std::vector<std::string> cvglScene::targetChoices() const
{
  std::vector<std::string> out{""};
  std::vector<std::pair<std::string, std::string>> unused;
  for (const ChainEntry &e : parseChain(names().chain, unused))
    if (e.kind == EntryKind::Target)
      out.push_back(e.name);
  return out;
}

std::vector<std::string> cvglScene::texChoices() const
{
  std::vector<std::string> out{""};
  for (const auto &n : m_cv_tex_names)
    out.push_back("cv_" + n);
  for (const auto &m : m_masks)
    if (m.shader != CvMaskShaderSpec::tag::Name)
      out.push_back(m.name);
  out.push_back(FeedbackShaderSpec::tag::Name);
  out.push_back(MixShaderSpec::tag::Name);
  for (const UserOperation &op : m_ops)
    out.push_back(op.name);
  const std::vector<std::string> targets = targetChoices();
  out.insert(out.end(), targets.begin() + 1, targets.end());
  out.push_back("camera");
  for (size_t n = 0; n < m_camera_slots.size(); ++n)
    out.push_back("camera_" + std::to_string(n));
  return out;
}

cvglScene::TexRef cvglScene::resolveTex(const std::string &name, const std::string &address,
                                        const Plan &plan, int position, const std::string &reader,
                                        bool drawable)
{
  TexRef r;
  const Lookup l = texLookup(name, position, plan.chain);
  auto maskRef = [&](const MaskProducer *m)
  {
    if (m && m->made && m->target)
    {
      r.channels = 2;
      r.id = m->target->getTexID();
    }
  };
  // A camera-space image is read through its source's placement; an unplaced source has no data.
  auto cameraRef = [&](const std::optional<Transform2D> &toScreen, glm::vec4 area, int channels,
                       GLuint id)
  {
    if (!toScreen)
      return;
    r.channels = channels;
    r.id = id;
    r.map = toScreen->sampleMatrix();
    r.bounds = visibleBounds(*toScreen, area);
  };
  auto screenRef = [&](GLuint id)
  {
    r.channels = 3;
    r.premultiplied = true;
    r.id = id;
  };
  switch (l.kind)
  {
  case Lookup::None:
    break;
  case Lookup::CvTex:
  {
    const CvTexSlot &slot = m_cv_textures.at(name.substr(3));
    if (slot.texture && slot.channels > 0)
      cameraRef(m_analysis_to_screen, m_analysis_area, slot.channels, slot.texture->getTexID());
    break;
  }
  case Lookup::Camera:
  {
    const CameraSlot &cam = l.index < 0 ? m_display_slot : m_camera_slots[l.index];
    if (!cam.texture || cam.channels <= 0)
      break;
    if (l.index < 0)
      cameraRef(m_analysis_to_screen, m_analysis_area, cam.channels, cam.texture->getTexID());
    else if (l.index < int(m_camera_to_screen.size()))
      cameraRef(m_camera_to_screen[l.index], m_camera_areas[l.index], cam.channels,
                cam.texture->getTexID());
    break;
  }
  case Lookup::Mask:
    maskRef(&m_masks[l.index]);
    break;
  case Lookup::Entry:
  {
    const ChainEntry &e = plan.chain[l.index];
    if (e.kind == EntryKind::Target)
    {
      const auto it = m_targets.find(e.name);
      if (it != m_targets.end() && it->second.made && it->second.fb)
        screenRef(it->second.fb->getTexID());
    }
    else if (e.kind == EntryKind::Feedback)
    {
      if (m_loop_made)
        screenRef(m_loop[m_loop_n]->getTexID());
    }
    else if (e.kind == EntryKind::Mix)
    {
      if (m_mix_made && m_mix)
        screenRef(m_mix->getTexID());
    }
    else if (e.kind == EntryKind::User)
    {
      const UserOperation &op = m_ops[e.op];
      if (op.made && op.target)
        screenRef(op.target->getTexID());
    }
    else
      maskRef(findMask(e.name));
    break;
  }
  case Lookup::Refused:
    warnOnce(address + " " + name + " " + reader,
             address + ": '" + name + "' is not made before " + reader +
                 (drawable ? "; drawing nothing there" : "; no data"));
    break;
  case Lookup::NotListed:
    warnOnce(address + " " + name,
             address + ": '" + name + "' is not in " + oscAddr("chain") + "; " +
                 (drawable ? "drawing nothing" : "no data"));
    break;
  case Lookup::Unknown:
  {
    std::string known;
    for (const std::string &n : texChoices())
      if (!n.empty())
        known += (known.empty() ? "" : ", ") + n;
    warnOnce(address + " " + name, address + ": no tex named '" + name + "' (known: " + known +
                                       "); " + (drawable ? "drawing nothing" : "no data"));
    break;
  }
  }
  return r;
}

void cvglScene::resolveConsumers(const Names &names, const Plan &plan, int position)
{
  const std::string reader = plan.chain.empty() || position >= plan.screen()
                                 ? "the screen"
                                 : plan.chain[position].name + ", which this drawable draws into";
  for (int k = 0; k < kConsumers; ++k)
  {
    Drawable &d = consumerDrawable(k);
    const auto drawn = plan.into.find(&d);
    if (drawn == plan.into.end() ||
        std::find(drawn->second.begin(), drawn->second.end(), position) == drawn->second.end())
      continue; // not drawn into this entry
    const std::string &name = names.consumer(k);
    TexRef r;
    if (name.empty())
      r.channels = k < 4 ? 0 : -1; // a layer draws nothing, a fill its solid colour
    else
      r = resolveTex(name, consumerAddress(k), plan, position, reader, true);
    auto *a = static_cast<FillShaderSpec::Attributes *>(d.attributes.get());
    a->channels = r.channels;
    a->fill_map = r.map;
    a->fill_bounds = r.bounds;
    a->premultiplied = r.premultiplied;
    a->screen_size = glm::vec2(glm::max(m_screen_size, glm::ivec2(1)));
    // Every sampler the program declares needs a complete texture, used or not.
    d.external_texture = r.channels > 0 ? r.id : m_absent_mask->getTexID();

    // The layer mask crops a layer's alpha; a fill has none.
    a->mask_channels = -1;
    a->mask_texture = m_absent_mask->getTexID();
    if (k < 4 && !names.layer_mask[k].empty())
    {
      const TexRef m =
          resolveTex(names.layer_mask[k], "/gl/layer/" + std::to_string(k + 1) + "/mask", plan,
                     position, reader, true);
      // No data hides, and so does a camera-space mask whose source is unplaced.
      a->mask_channels = m.channels;
      a->mask_map = m.map;
      a->mask_bounds = m.bounds;
      if (a->mask_channels > 0)
        a->mask_texture = m.id;
    }
  }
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


void cvglScene::updateFromAnalysis(const AnalysisResults &results, float resize_factor)
{
  clearDynamic();

  float half_w = results.data.halfW;
  float half_h = results.data.halfH;

  m_geometry_extractor.build(results.data, m_drawables, resize_factor, m_defect);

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
  // The map is unordered, so ties break on the name to keep the order deterministic.
  std::stable_sort(m_draw_order_cache.begin(), m_draw_order_cache.end(),
                   [](const Drawable *a, const Drawable *b)
                   {
                     if (a->draw_order != b->draw_order)
                       return a->draw_order < b->draw_order;
                     return a->name < b->name;
                   });
  m_draw_order_dirty = false;
}

std::vector<Parameter> cvglScene::getParameters()
{
  std::vector<Parameter> params = builtInParameters();
  std::vector<Parameter> ops = operationParameters();
  params.insert(params.end(), std::make_move_iterator(ops.begin()),
                std::make_move_iterator(ops.end()));
  return params;
}

Parameter cvglScene::nameParam(std::string address, const std::string &description,
                               const Choices &choices, Field field)
{
  return param::Choice(
      std::move(address), description, choices,
      [this, field]()
      {
        std::lock_guard<std::mutex> lock(m_names_lock);
        return field(m_names);
      },
      [this, field](const std::string &v)
      {
        std::lock_guard<std::mutex> lock(m_names_lock);
        field(m_names) = v;
      });
}

// Each operation's inputs under /<name>/, in file order. A value's pointer stays valid: values is
// made by loadOperations and m_ops does not change size after it.
std::vector<Parameter> cvglScene::operationParameters()
{
  std::vector<Parameter> out;
  const Choices tex_choices = [this]() { return texChoices(); };
  for (UserOperation &op : m_ops)
  {
    if (!op.desc)
      continue;
    for (const IsfInput &in : op.desc->inputs)
    {
      const std::string address = oscAddr(op.name + "/" + in.name);
      auto describe = [&](const char *type)
      { return (in.label.empty() ? in.name : in.label) + " [" + type + "]"; };
      if (in.type == IsfType::Image)
      {
        const std::string key = op.name + "/" + in.name;
        out.push_back(nameParam(address, describe("image") + ": any tex name (\"\" = no data)",
                                tex_choices,
                                [key](Names &n) -> std::string & { return n.op_images[key]; }));
        continue;
      }
      UserValue *v = &op.values.at(in.name);
      auto at = [](const std::optional<std::vector<double>> &d, size_t i, float fallback)
      { return d ? float((*d)[i]) : fallback; };
      switch (in.type)
      {
      case IsfType::Float:
        out.push_back(param::Float(
            address, describe("float"), [v]() { return v->v.x; }, [v](float x) { v->v.x = x; },
            at(in.min, 0, 0.0f), at(in.max, 0, 1.0f)));
        break;
      case IsfType::Bool:
        out.push_back(param::Bool(
            address, describe("bool"), [v]() { return v->i != 0; },
            [v](bool x) { v->i = x ? 1 : 0; }));
        break;
      case IsfType::Long:
        out.push_back(param::Int(
            address, describe("long"), [v]() { return v->i; }, [v](int x) { v->i = x; },
            at(in.min, 0, 0.0f), at(in.max, 0, 10.0f)));
        break;
      case IsfType::Color:
        out.push_back(param::Color(address, describe("color"), v->v));
        break;
      case IsfType::Point2D:
      {
        // One range for both components.
        const float lo = in.min ? std::min(float((*in.min)[0]), float((*in.min)[1])) : 0.0f;
        const float hi = in.max ? std::max(float((*in.max)[0]), float((*in.max)[1])) : 1.0f;
        out.push_back(param::FloatArray(
            address, describe("point2D"), [v]() { return std::vector<float>{v->v.x, v->v.y}; },
            [v](const OSCAtomVector &m)
            {
              if (m.size() < 2)
                return;
              v->v.x = m.get<float>(0);
              v->v.y = m.get<float>(1);
            },
            lo, hi));
        break;
      }
      case IsfType::Image:
        break;
      }
    }
  }
  return out;
}

std::vector<Parameter> cvglScene::builtInParameters()
{
  std::vector<Parameter> final_params;

  // Iterate through all drawable objects in the scene
  for (auto &[obj_name, drawable] : m_drawables)
  {
    if (drawable.mesh)
    {
      auto mesh_params = drawable.mesh->getParameters();
      final_params.insert(final_params.end(), mesh_params.begin(), mesh_params.end());
    }

    const std::string &prefix = drawable.osc_prefix;

    // Every drawable can be switched on and off. The name is captured, not the map element.
    final_params.push_back(param::Bool(
        oscAddr(prefix + "/enable"), "Enable/disable " + prefix + ".",
        [this, name = obj_name]()
        {
          auto it = m_drawables.find(name);
          return it != m_drawables.end() && it->second.enabled;
        },
        [this, name = obj_name](bool v) { this->setEnabled(name, v); }));

    // Stacking order, on every drawable.
    final_params.push_back(param::Int(
        oscAddr(prefix + "/order"), "Draw order of " + prefix + " (higher draws later, on top).",
        [this, name = obj_name]()
        {
          auto it = m_drawables.find(name);
          return it == m_drawables.end() ? 0 : it->second.draw_order;
        },
        [this, name = obj_name](int v)
        {
          auto it = m_drawables.find(name);
          if (it == m_drawables.end())
            return;
          it->second.draw_order = v;
          m_draw_order_dirty = true;
        },
        -1000.0f, 1000.0f));

    // Where it is drawn: "screen" and/or the targets /chain lists, separated by spaces; "" draws
    // it nowhere.
    final_params.push_back(param::String(
        oscAddr(prefix + "/to"),
        "Where " + prefix +
            " is drawn: screen and/or targets listed in " + oscAddr("chain") +
            ", separated by spaces "
            "(\"\" = nowhere).",
        [this, name = obj_name]()
        {
          std::lock_guard<std::mutex> lock(m_names_lock);
          return m_names.to[name];
        },
        [this, name = obj_name](const std::string &v)
        {
          std::lock_guard<std::mutex> lock(m_names_lock);
          m_names.to[name] = v;
        }));

    // The shader spec binds its parameters to this drawable's attribute block.
    if (m_shader_specs.count(drawable.shader_name))
    {
      const auto &spec = m_shader_specs.at(drawable.shader_name);
      for (auto &p : spec->bindParameters(*drawable.attributes))
      {
        p.address = oscAddr(prefix + "/" + p.address);
        final_params.push_back(std::move(p));
      }
    }
  }

  // Parameters that belong to the scene rather than to one drawable.
  if (m_feedback_attrs)
  {
    for (auto &p : m_shader_specs.at(FeedbackShaderSpec::tag::Name)->bindParameters(*m_feedback_attrs))
    {
      p.address = "/gl/feedback/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  if (m_flow_attrs)
  {
    for (auto &p : m_shader_specs.at(FlowShaderSpec::tag::Name)->bindParameters(*m_flow_attrs))
    {
      p.address = "/gl/flow/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  if (m_mix_attrs)
  {
    for (auto &p : m_shader_specs.at(MixShaderSpec::tag::Name)->bindParameters(*m_mix_attrs))
    {
      p.address = "/gl/mix/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  for (auto &m : m_masks)
  {
    for (auto &p : m_shader_specs.at(m.shader)->bindParameters(*m.attrs))
    {
      p.address = oscAddr(m.name + "/" + p.address);
      final_params.push_back(std::move(p));
    }
  }
  std::string chain_help =
      "The targets and operations in run order, separated by spaces: targets are free names "
      "([a-z0-9_]+, up to 8), the operations lumakey, mask_combine, feedback and mix (listing "
      "feedback switches the loop on). The screen is implicit and last.";
  if (!m_ops.empty())
  {
    chain_help += " User operations:";
    for (const UserOperation &op : m_ops)
      chain_help += " " + op.name +
                    (op.desc && !op.desc->description.empty() ? " (" + op.desc->description + ")"
                                                              : "");
  }
  final_params.push_back(param::String(
      "/gl/chain", chain_help,
      [this]()
      {
        std::lock_guard<std::mutex> lock(m_names_lock);
        return m_names.chain;
      },
      [this](const std::string &v)
      {
        std::lock_guard<std::mutex> lock(m_names_lock);
        m_names.chain = v;
      }));
  // Which mask scales each gain, by name; "" = none. The getter returns the name as set.
  std::vector<std::string> mask_choices{""};
  for (const auto &m : m_masks)
    mask_choices.push_back(m.name);
  // mask_combine's inputs: the masks before it.
  std::vector<std::string> input_choices{""};
  for (const auto &m : m_masks)
  {
    if (m.name == MaskCombineShaderSpec::tag::Name)
      break;
    input_choices.push_back(m.name);
  }
  auto fixed = [](std::vector<std::string> v) -> Choices
  { return [v = std::move(v)]() { return v; }; };
  final_params.push_back(
      nameParam("/gl/feedback/pregain/mask", "Name of the mask on pregain (\"\" = none).",
                fixed(mask_choices), [](Names &n) -> std::string & { return n.pregain; }));
  final_params.push_back(nameParam("/gl/feedback/fb/mask", "Name of the mask on fb (\"\" = none).",
                                   fixed(mask_choices),
                                   [](Names &n) -> std::string & { return n.fb; }));
  final_params.push_back(
      nameParam("/gl/mask_combine/a", "Name of mask_combine's first mask (\"\" = none).",
                fixed(input_choices), [](Names &n) -> std::string & { return n.combine_a; }));
  final_params.push_back(
      nameParam("/gl/mask_combine/b", "Name of mask_combine's second mask (\"\" = none).",
                fixed(input_choices), [](Names &n) -> std::string & { return n.combine_b; }));
  final_params.push_back(nameParam(
      "/gl/feedback/in",
      "The target the loop takes in (\"\" = nothing: the loop holds only its trails).", [this]()
      { return targetChoices(); }, [](Names &n) -> std::string & { return n.feedback_in; }));
  const Choices tex_choices = [this]() { return texChoices(); };
  final_params.push_back(nameParam(
      "/gl/lumakey/in", "The tex lumakey keys: any tex name (\"\" = no data).",
      [this]() { return texChoices(); }, [](Names &n) -> std::string & { return n.lumakey_in; }));
  final_params.push_back(nameParam("/gl/mix/a",
                                   "The tex mix reads as a: any tex name (\"\" = no data).",
                                   tex_choices, [](Names &n) -> std::string & { return n.mix_a; }));
  final_params.push_back(nameParam("/gl/mix/b",
                                   "The tex mix reads as b: any tex name (\"\" = no data).",
                                   tex_choices, [](Names &n) -> std::string & { return n.mix_b; }));
  final_params.push_back(nameParam("/gl/mix/amount/mask",
                                   "The tex that scales mix's amount: its value times its "
                                   "coverage, a colour tex's alpha; no data is 0 (\"\" = no mask).",
                                   tex_choices,
                                   [](Names &n) -> std::string & { return n.mix_mask; }));
  // The tex a layer or fill names: a CV tex, a GL mask, the loop, a target or a camera frame.
  for (int k = 0; k < kConsumers; ++k)
  {
    const std::string what =
        k < 4 ? "layer " + std::to_string(k + 1) + " shows"
              : (k == 4 ? "the contour is filled with" : "the filled hull is filled with");
    final_params.push_back(param::Choice(
        consumerAddress(k),
        "Name of the tex " + what +
            " (cv_<name>: a CV tex; a mask; feedback: the loop; a target listed in " +
            oscAddr("chain") + "; camera: "
            "the analysed frame; camera_<n>: camera n's newest frame; \"\" = none for a layer, its "
            "colour for a fill).",
        tex_choices,
        [this, k]()
        {
          std::lock_guard<std::mutex> lock(m_names_lock);
          return m_names.consumer(k);
        },
        [this, k](const std::string &v)
        {
          std::lock_guard<std::mutex> lock(m_names_lock);
          m_names.consumer(k) = v;
        }));
    if (k < 4)
    {
      // A crop: the layer's alpha is multiplied by what the named tex would show as alpha.
      const std::string layer = "/gl/layer/" + std::to_string(k + 1) + "/mask";
      final_params.push_back(param::Choice(
          layer,
          "Name of the tex that crops layer " + std::to_string(k + 1) +
              ": its value times its coverage, a colour tex's alpha; no data hides (\"\" = no "
              "crop).",
          tex_choices,
          [this, k]()
          {
            std::lock_guard<std::mutex> lock(m_names_lock);
            return m_names.layer_mask[k];
          },
          [this, k](const std::string &v)
          {
            std::lock_guard<std::mutex> lock(m_names_lock);
            m_names.layer_mask[k] = v;
          }));
      auto *attrs = static_cast<FillShaderSpec::Attributes *>(
          m_drawables.at(object::Layer[k]).attributes.get());
      final_params.push_back(param::Bool(layer + "/invert",
                                         "The crop as 1 - mask, coverage included (0 = off).",
                                         attrs->mask_invert));
    }
  }
  final_params.push_back(param::Float("/gl/defect/line/width", "Line width for defects (pixels).",
                                      m_defect.line_width, 0.f, 10.f));
  final_params.push_back(param::Float("/gl/defect/dot/radius", "Dot radius for defects (pixels).",
                                      m_defect.dot_radius, 0.f, 20.f));
  final_params.push_back(param::Float("/gl/defect/min_depth",
                                      "Minimum depth threshold for defects.", m_defect.min_depth,
                                      0.f, 20.f));

  // Lua Drawables
  final_params.push_back(param::Raw(
      "/gl/lua_shape/points", "Set lua shape points (x1,y1,x2,y2,...).",
      [this](const auto &v)
      {
        std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
        m_lua_shape_points.clear();
        size_t count = v.size();
        for (size_t i = 0; i + 1 < count; i += 2)
        {
          m_lua_shape_points.emplace_back(v.template get<float>(i), v.template get<float>(i + 1));
        }
        m_lua_shape_dirty = true;
      }));

  // lua_bezier
  final_params.push_back(param::Raw("/gl/lua_bezier/resolution", "Set bezier curve resolution.",
                                    [this](const auto &v)
                                    {
                                      std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
                                      m_lua_bezier_resolution = v.getInt();
                                    }));

  final_params.push_back(param::Raw(
      "/gl/lua_bezier/points", "Set lua bezier control points (x1,y1,x2,y2,...).",
      [this](const auto &v)
      {
        std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
        m_lua_bezier_points.clear();
        size_t count = v.size();
        for (size_t i = 0; i + 1 < count; i += 2)
        {
          m_lua_bezier_points.emplace_back(v.template get<float>(i), v.template get<float>(i + 1));
        }
        m_lua_bezier_dirty = true;
      }));

  // Where each camera's picture sits in the screen: its area, and the fit inside it.
  for (int id = 0; id < int(m_camera_slots.size()); ++id)
  {
    const std::string base = "/video/" + std::to_string(id);
    final_params.push_back(param::Choice(
        base + "/fit",
        "How camera " + std::to_string(id) +
            "'s picture sits in its area: fit (the whole picture, bars) or fill (covers the area, "
            "crops).",
        std::vector<std::string>{"fit", "fill"},
        [this, id]() { return placementOf(id).fit == Fit::Fill ? std::string("fill") : "fit"; },
        [this, id, address = base + "/fit"](const std::string &v)
        {
          if (v != "fit" && v != "fill")
          {
            std::cerr << "\033[1;33m[cvglScene] " << address << ": '" << v
                      << "' is not fit or fill; unchanged\033[0m" << std::endl;
            return;
          }
          std::lock_guard<std::mutex> lock(m_placement_lock);
          if (id < int(m_placements.size()))
            m_placements[id].fit = v == "fill" ? Fit::Fill : Fit::Fit;
        }));
    final_params.push_back(param::FloatArray(
        base + "/area",
        "The part of the screen camera " + std::to_string(id) +
            "'s picture is placed in: x y w h in 0-1, top-left origin, Y down (w and h above 0).",
        [this, id]()
        {
          const glm::vec4 a = placementOf(id).area;
          return std::vector<float>{a.x, a.y, a.z, a.w};
        },
        [this, id, address = base + "/area"](const OSCAtomVector &v)
        {
          std::vector<float> values;
          for (size_t i = 0; i < v.size(); ++i)
            values.push_back(v.get<float>(i));
          if (values.size() != 4 || !(values[2] > 0.0f) || !(values[3] > 0.0f))
          {
            std::string text;
            for (float x : values)
              text += (text.empty() ? "" : " ") + std::to_string(x);
            std::cerr << "\033[1;33m[cvglScene] " << address << ": '" << text
                      << "' is not x y w h with w and h above 0; unchanged\033[0m" << std::endl;
            return;
          }
          std::lock_guard<std::mutex> lock(m_placement_lock);
          if (id < int(m_placements.size()))
            m_placements[id].area = glm::vec4(values[0], values[1], values[2], values[3]);
        },
        0.0f, 1.0f));
  }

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

