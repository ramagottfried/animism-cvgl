// Scene: the passes — targets, the loop, mix, masks, tex resolution.
#include "gl/scene/Scene.hpp"
#include "gl/scene/SceneHelpers.hpp"
#include "gl/Transform2D.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include <algorithm>

using scene_helpers::oscAddr;
using scene_plan::ChainEntry;
using scene_plan::EntryKind;
using scene_plan::Lookup;
using scene_plan::Names;
using scene_plan::Plan;
using scene_plan::TexRef;

GLuint Scene::getTexture(const std::string &name) const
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

Scene::MaskProducer *Scene::findMask(const std::string &name)
{
  for (auto &m : m_masks)
    if (m.name == name)
      return &m;
  return nullptr;
}

const Scene::MaskProducer *Scene::findMask(const std::string &name) const
{
  for (const auto &m : m_masks)
    if (m.name == name)
      return &m;
  return nullptr;
}

int Scene::maskIndex(const std::string &name) const
{
  for (size_t i = 0; i < m_masks.size(); ++i)
    if (m_masks[i].name == name)
      return int(i);
  return -1;
}

// Makes each listed target that does not exist yet, frees those no longer listed and the loop's
// pair when the loop is not listed.
void Scene::syncTargets(const Plan &plan)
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
    t.fb = std::make_unique<Framebuffer>(m_screen_size.x, m_screen_size.y, GL_RGBA16F);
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
void Scene::runLoopPass(const Names &nm, const Plan &plan, int position, float dt, bool fresh)
{
  if (!m_loop[0])
  {
    for (auto &buffer : m_loop)
    {
      buffer = std::make_unique<Framebuffer>(m_screen_size.x, m_screen_size.y, GL_RGBA32F);
      buffer->clear();
    }
    m_flow.forgetField(); // an old field must not move the new trails
  }
  m_loop_n = 1 - m_loop_n;
  Framebuffer &current = *m_loop[m_loop_n];
  Framebuffer &previous = *m_loop[1 - m_loop_n];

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

  Shader *shader = m_renderer->getShader(FeedbackShaderSpec::tag::Name);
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
  const GLuint field = m_flow.fieldTexture();
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, field ? field : m_absent_mask->getTexID());
  glActiveTexture(GL_TEXTURE3);
  glBindTexture(GL_TEXTURE_2D, pregain ? pregain : m_absent_mask->getTexID());
  glActiveTexture(GL_TEXTURE4);
  glBindTexture(GL_TEXTURE_2D, fb ? fb : m_absent_mask->getTexID());
  m_quad->draw(GL_TRIANGLES);
  glActiveTexture(GL_TEXTURE0);
  m_loop_made = true;
}

// GLSL mix(a, b, w) of two texes into m_mix, at the screen's size; every pixel is written.
void Scene::runMixPass(const Names &nm, const Plan &plan, int position)
{
  const int w = m_screen_size.x, h = m_screen_size.y;
  if (!m_mix)
    m_mix = std::make_unique<Framebuffer>(w, h, GL_RGBA16F);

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
  Shader *shader = m_renderer->getShader(MixShaderSpec::tag::Name);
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

GLuint Scene::resolveMask(const std::string &name, const std::string &address, const Plan &plan,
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
void Scene::runMaskPass(MaskProducer &mask, const Names &nm, const Plan &plan, int position,
                            bool fresh)
{
  mask.made = true; // also when it only clears to no data
  const int w = m_screen_size.x, h = m_screen_size.y;
  if (!mask.target)
    mask.target = std::make_unique<Framebuffer>(w, h, GL_RG8);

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
    ma->aspect = m_flow.aspect();
    ma->fresh = fresh ? 1.0f : 0.0f;
    // A stale or missing field is never read, but the sampler needs a complete texture.
    const GLuint field = m_flow.fieldTexture();
    input = field ? field : m_absent_mask->getTexID();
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

  Shader *shader = m_renderer->getShader(mask.shader);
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

Drawable &Scene::consumerDrawable(int k)
{
  return m_drawables.at(k < 4 ? object::Layer[k]
                              : (k == 4 ? object::AutoContour : object::AutoHullFilled));
}

const Drawable &Scene::consumerDrawable(int k) const
{
  return m_drawables.at(k < 4 ? object::Layer[k]
                              : (k == 4 ? object::AutoContour : object::AutoHullFilled));
}

std::string Scene::consumerAddress(int k)
{
  if (k < 4)
    return "/gl/layer/" + std::to_string(k + 1) + "/tex";
  return k == 4 ? "/gl/contour/tex" : "/gl/hull/filled/tex";
}

TexRef Scene::resolveTex(const std::string &name, const std::string &address, const Plan &plan,
                         int position, const std::string &reader, bool drawable)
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

void Scene::resolveConsumers(const Names &names, const Plan &plan, int position)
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
