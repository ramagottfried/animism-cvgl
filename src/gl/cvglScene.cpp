#include "cvglScene.hpp"
#include "ParameterHelpers.hpp"
#include "StandardShaderSpecs.hpp"
#include "cvglContourGeometryExtractor.h"
#include "cvglLineObject.h"
#include "cvglStandardObject.h"
#include <algorithm>
#include <iostream>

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
  registerDrawable({.name = object::Frame,
                    .shader = ScreenShaderSpec::tag::Name,
                    .enabled = true,
                    .is_static = true,
                    .draw_order = 0});
  // CV image layers (each shows a named CV tex): after the loop's layer, before the contours.
  static const char *const cvimage_prefix[4] = {"cvimage/1", "cvimage/2", "cvimage/3", "cvimage/4"};
  for (int i = 0; i < 4; ++i)
    registerDrawable({.name = object::CvImage[i],
                      .shader = CvImageShaderSpec::tag::Name,
                      .color = glm::vec4(1.0f, 0.0f, 1.0f, 0.8f),
                      .is_static = true,
                      .draw_order = 2 + i,
                      .osc_prefix = cvimage_prefix[i]});
  registerDrawable({.name = object::AutoContour,
                    .shader = SolidShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 0.5f, 1.0f, 0.2f),
                    .draw_order = 6,
                    .osc_prefix = "contour"});
  registerDrawable({.name = object::TexturedContour,
                    .shader = ScreenShaderSpec::tag::Name,
                    .draw_order = 7});
  // The filled hull draws behind its outline.
  registerDrawable({.name = object::AutoHullFilled,
                    .shader = SolidShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 0.0f, 1.0f, 0.3f),
                    .enabled = true,
                    .draw_order = 9,
                    .osc_prefix = "hull/filled"});
  registerDrawable({.name = object::AutoHull,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 0.0f, 1.0f, 1.0f),
                    .enabled = true,
                    .draw_order = 10,
                    .osc_prefix = "hull"});
  registerDrawable({.name = object::AutoMinRect,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 1.0f, 1.0f, 0.9f),
                    .enabled = true,
                    .draw_order = 11,
                    .osc_prefix = "minrect"});
  registerDrawable({.name = object::LuaShape,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 1.0f, 0.0f, 1.0f),
                    .enabled = true,
                    .draw_order = 15});
  registerDrawable({.name = object::LuaBezier,
                    .shader = LineExtrudeShaderSpec::tag::Name,
                    .color = glm::vec4(0.0f, 1.0f, 1.0f, 1.0f),
                    .enabled = true,
                    .draw_order = 16});
  registerDrawable({.name = object::DefectLines,
                    .shader = SolidShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 1.0f, 1.0f, 0.5f),
                    .enabled = true,
                    .draw_order = 20,
                    .osc_prefix = "defect/line"});
  registerDrawable({.name = object::DefectDots,
                    .shader = SolidShaderSpec::tag::Name,
                    .color = glm::vec4(1.0f, 1.0f, 1.0f, 0.5f),
                    .enabled = true,
                    .draw_order = 21,
                    .osc_prefix = "defect/dot"});

  // The loop's switch is this drawable's own /feedback/enable. It draws the loop buffer above the
  // frame and below everything else, and is never itself routed into the loop.
  registerDrawable({.name = object::Feedback,
                    .shader = CompositeShaderSpec::tag::Name,
                    .is_static = true,
                    .draw_order = 1});
  m_feedback_attrs = m_shader_specs.at(FeedbackShaderSpec::tag::Name)->createAttributes();
  m_flow_attrs = m_shader_specs.at(FlowShaderSpec::tag::Name)->createAttributes();
  for (const char *name : {LumakeyShaderSpec::tag::Name, MotionShaderSpec::tag::Name,
                           MaskCombineShaderSpec::tag::Name})
    m_masks.push_back({name, name, m_shader_specs.at(name)->createAttributes(), nullptr});
  // No mask: value 1, coverage 0. Also a complete texture for any sampler with nothing to read.
  m_absent_mask = std::make_unique<cvglFramebuffer>(1, 1, GL_RG8);
  {
    const unsigned char absent[2] = {255, 0};
    GLint align = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, m_absent_mask->getTexID());
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RG, GL_UNSIGNED_BYTE, absent);
    glBindTexture(GL_TEXTURE_2D, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, align);
  }
  m_feedback_quad = std::make_unique<cvglStandardObject>();
  m_feedback_quad->updateWithQuad(cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 0, 1, 1));
  m_feedback_quad->upload();

  // 6. Create geometry for static objects
  // We pass inverted Y texture coordinates (y=1, height=-1) to flip the video frame vertically.
  updateWithQuad(object::Frame, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
  for (int i = 0; i < 4; ++i)
    updateWithQuad(object::CvImage[i], cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 1, 1, -1));
  // Framebuffer textures are bottom-up like GL's own coordinates: no flip.
  updateWithQuad(object::Feedback, cv::Rect2f(-1, -1, 2, 2), cv::Rect2f(0, 0, 1, 1));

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

void cvglScene::render(const glm::mat4 &transform, float aspectRatio, int windowHeight,
                       cvglFeedbackTargets *targets, float dt)
{
  if (m_draw_order_dirty)
  {
    sortDrawables();
  }
  RenderContext context = {aspectRatio, windowHeight};
  m_scene_time += dt;

  // Each cvimage layer shows the tex its name resolves to, or nothing.
  for (int i = 0; i < 4; ++i)
  {
    std::string set_name;
    {
      std::lock_guard<std::mutex> lock(m_cvimage_lock);
      set_name = m_cvimage_tex[i];
    }
    Drawable &layer = m_drawables.at(object::CvImage[i]);
    const std::string known = resolveCvTex(set_name);
    int channels = 0;
    GLuint id = 0;
    if (!known.empty())
    {
      const CvTexSlot &slot = m_cv_texes.at(known);
      if (slot.texture && slot.channels > 0)
      {
        channels = slot.channels;
        id = slot.texture->getTexID();
      }
    }
    else if (layer.enabled && !set_name.empty() &&
             m_mask_warned.insert("/cvimage/" + std::to_string(i + 1) + "/tex " + set_name).second)
    {
      std::string list;
      for (const auto &n : m_cv_tex_names)
        list += (list.empty() ? "" : ", ") + ("cv_" + n);
      std::cerr << "\033[1;33m[cvglScene] /cvimage/" << (i + 1) << "/tex: no tex named '"
                << set_name << "' (known: " << list << "); drawing nothing\033[0m" << std::endl;
    }
    layer.external_texture = id;
    static_cast<CvImageShaderSpec::Attributes *>(layer.attributes.get())->channels = channels;
  }

  Drawable &loop = m_drawables.at(object::Feedback);
  const bool active = loop.enabled && targets;

  if (active)
  {
    const bool reallocated = targets->prepare();
    if (!targets->ready())
    {
      // Nothing to render into yet (zero-sized framebuffer): a plain frame.
      m_feedback_was_active = false;
      forgetFlow();
    }
    else
    {
      // Trails from an earlier activation must not come back.
      if (reallocated || !m_feedback_was_active)
      {
        targets->current().clear();
        targets->previous().clear();
        m_field_valid = false; // an old field must not move the new trails
      }
      m_feedback_was_active = true;
      targets->swap(); // current() is what this frame writes, previous() last frame's

      auto *attrs = static_cast<FeedbackShaderSpec::Attributes *>(m_feedback_attrs.get());

      // The mask names, as set; one that nothing makes is warned about once per address and name.
      const MaskNames names = maskNames();
      MaskProducer *pregain_mask = findMask(names.pregain);
      MaskProducer *fb_mask = findMask(names.fb);
      const int combine_index = maskIndex(MaskCombineShaderSpec::tag::Name);
      auto warnUnknown = [this](const char *address, const std::string &name, int index, int limit)
      {
        // Valid when it names a producer before limit (limit -1: any producer).
        if (name.empty() || (index >= 0 && (limit < 0 || index < limit)) ||
            !m_mask_warned.insert(std::string(address) + " " + name).second)
          return;
        std::string known;
        for (const auto &m : m_masks)
          known += (known.empty() ? "" : ", ") + m.name;
        std::cerr << "\033[1;33m[cvglScene] " << address << ": ";
        if (index < 0)
          std::cerr << "no mask named '" << name << "' (known: " << known << ")";
        else
          std::cerr << "'" << name << "' is not before " << MaskCombineShaderSpec::tag::Name
                    << " in the mask table";
        std::cerr << "; acting as no mask\033[0m" << std::endl;
      };
      warnUnknown("/feedback/pregain/mask", names.pregain, maskIndex(names.pregain), -1);
      warnUnknown("/feedback/fb/mask", names.fb, maskIndex(names.fb), -1);
      warnUnknown("/mask_combine/a", names.combine_a, maskIndex(names.combine_a), combine_index);
      warnUnknown("/mask_combine/b", names.combine_b, maskIndex(names.combine_b), combine_index);

      // Screen texcoords -> the Frame quad's texcoords, through the inverse of transform's 2D
      // affine part: p = 2s - 1, q = L^-1 (p - t), u = ((q.x + 1) / 2, (1 - q.y) / 2).
      const glm::mat2 L(transform[0][0], transform[0][1], transform[1][0], transform[1][1]);
      const glm::vec2 t(transform[3][0], transform[3][1]);
      const bool mapped = std::fabs(glm::determinant(L)) > 1e-9f;
      if (mapped)
      {
        const glm::mat2 Li = glm::inverse(L);
        const glm::vec2 b = -(Li * t);
        const glm::mat3 S(2, 0, 0, 0, 2, 0, -1, -1, 1);
        const glm::mat3 A(Li[0][0], Li[0][1], 0, Li[1][0], Li[1][1], 0, b.x, b.y, 1);
        const glm::mat3 U(0.5f, 0, 0, 0, -0.5f, 0, 0.5f, 0.5f, 1);
        attrs->screen_to_cam = U * A * S;
        attrs->vel_to_screen = L * glm::mat2(1, 0, 0, -1);
      }

      // Flow: a camera frame that arrived since the last render gives a new field, then the
      // displacement for this frame.
      if (flowWanted(names))
        runFlowPass();
      else
        forgetFlow();
      const bool fresh = m_field_valid && m_scene_time - m_field_time <= 1.0;
      attrs->step = (mapped && fresh) ? attrs->amt * dt : 0.0f;

      // Pass 1: this frame's flagged drawables, alone, into the layer.
      m_pass_list.clear();
      for (const Drawable *d : m_draw_order_cache)
        if (d->feedback != 0)
          m_pass_list.push_back(d);
      targets->layer().clear();
      m_renderer->draw(m_pass_list, m_shader_specs, transform, context);

      // The needed masks, each made once, in table order so a producer's inputs are this frame's.
      const std::vector<bool> needed = neededMasks(names);
      for (size_t i = 0; i < m_masks.size(); ++i)
        if (needed[i])
          runMaskPass(m_masks[i], names, *targets, mapped, fresh);

      // Pass 2: new content over the faded trails, into fb[n].
      attrs->k = FeedbackShaderSpec::computeK(attrs->decay, attrs->fb, dt);
      attrs->fb_mask_exp = dt > 0.0f ? 60.0f * dt : 0.0f;
      cvglShader *shader = m_renderer->getShader(FeedbackShaderSpec::tag::Name);
      const auto &spec = m_shader_specs.at(FeedbackShaderSpec::tag::Name);
      targets->current().bind();
      glDisable(GL_BLEND);
      shader->use();
      spec->setupUniforms(shader, attrs, context);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, targets->layer().getTexID());
      glActiveTexture(GL_TEXTURE1);
      glBindTexture(GL_TEXTURE_2D, targets->previous().getTexID());
      // With no field the shader never reads unit 2 (step 0), but the driver checks every sampler
      // the program declares: texture 0 there is "unloadable" (macOS logs it). Any complete
      // texture will do.
      glActiveTexture(GL_TEXTURE2);
      glBindTexture(GL_TEXTURE_2D,
                    m_flow ? m_flow->field().getTexID() : targets->layer().getTexID());
      glActiveTexture(GL_TEXTURE3);
      glBindTexture(GL_TEXTURE_2D,
                    pregain_mask ? pregain_mask->target->getTexID() : m_absent_mask->getTexID());
      glActiveTexture(GL_TEXTURE4);
      glBindTexture(GL_TEXTURE_2D,
                    fb_mask ? fb_mask->target->getTexID() : m_absent_mask->getTexID());
      m_feedback_quad->draw(GL_TRIANGLES);
      glActiveTexture(GL_TEXTURE0);

      // Pass 3: everything not routed only into the loop, and the loop buffer, to the screen.
      loop.external_texture = targets->current().getTexID();
      targets->bindScreen();
      m_pass_list.clear();
      for (const Drawable *d : m_draw_order_cache)
        if (d->feedback != 1)
          m_pass_list.push_back(d);
      m_renderer->draw(m_pass_list, m_shader_specs, transform, context);
      return;
    }
  }
  else
  {
    m_feedback_was_active = false;
    forgetFlow();
  }

  // Inactive: everything straight to the screen, flagged or not. The loop buffer is not drawn.
  m_pass_list.clear();
  for (const Drawable *d : m_draw_order_cache)
    if (d != &loop)
      m_pass_list.push_back(d);
  m_renderer->draw(m_pass_list, m_shader_specs, transform, context);
}

GLuint cvglScene::feedbackTexture() const
{
  auto it = m_drawables.find(object::Feedback);
  return it == m_drawables.end() ? 0 : it->second.external_texture;
}

GLuint cvglScene::flowFieldTexture() const
{
  return m_flow ? m_flow->field().getTexID() : 0;
}

GLuint cvglScene::maskTexture(const std::string &name) const
{
  const MaskProducer *m = findMask(name);
  return m && m->target ? m->target->getTexID() : 0;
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

cvglScene::MaskNames cvglScene::maskNames() const
{
  std::lock_guard<std::mutex> lock(m_mask_names_lock);
  return m_mask_names;
}

int cvglScene::maskIndex(const std::string &name) const
{
  for (size_t i = 0; i < m_masks.size(); ++i)
    if (m_masks[i].name == name)
      return int(i);
  return -1;
}

// One pass backwards marks them: every input is earlier, so by the time the pass reaches a producer
// every later reader has already marked it.
std::vector<bool> cvglScene::neededMasks(const MaskNames &names) const
{
  std::vector<bool> needed(m_masks.size(), false);
  for (const std::string *n : {&names.pregain, &names.fb})
    if (const int i = maskIndex(*n); i >= 0)
      needed[i] = true;
  for (int i = int(m_masks.size()) - 1; i >= 0; --i)
  {
    if (!needed[i] || m_masks[i].name != MaskCombineShaderSpec::tag::Name)
      continue;
    for (const std::string *n : {&names.combine_a, &names.combine_b})
      if (const int j = maskIndex(*n); j >= 0 && j < i)
        needed[j] = true;
  }
  return needed;
}

// Draws one mask into its target, at the loop layer's size. Runs after pass 1, so the layer is
// this frame's.
void cvglScene::runMaskPass(MaskProducer &mask, const MaskNames &names,
                            cvglFeedbackTargets &targets, bool mapped, bool fresh)
{
  const int w = targets.layer().getWidth(), h = targets.layer().getHeight();
  if (!mask.target || mask.target->getWidth() != w || mask.target->getHeight() != h)
    mask.target = std::make_unique<cvglFramebuffer>(w, h, GL_RG8);

  const bool cv = mask.shader == CvMaskShaderSpec::tag::Name;
  const CvTexSlot *cv_slot = cv ? &m_cv_texes.at(mask.name.substr(3)) : nullptr;
  if (cv && (!mapped || cv_slot->channels == 0 || !cv_slot->texture))
  {
    mask.target->clear(); // no data anywhere
    return;
  }

  const bool motion = mask.shader == MotionShaderSpec::tag::Name;
  if (motion && !mapped)
  {
    mask.target->clear(); // no data anywhere
    return;
  }

  GLuint input = targets.layer().getTexID();
  if (motion)
  {
    auto *ma = static_cast<MotionShaderSpec::Attributes *>(mask.attrs.get());
    auto *fb = static_cast<FeedbackShaderSpec::Attributes *>(m_feedback_attrs.get());
    ma->screen_to_cam = fb->screen_to_cam;
    ma->aspect = m_flow ? float(m_flow->width()) / float(m_flow->height()) : 1.0f;
    ma->fresh = fresh ? 1.0f : 0.0f;
    // A stale or missing field is never read, but the sampler needs a complete texture.
    input = m_flow ? m_flow->field().getTexID() : m_absent_mask->getTexID();
  }

  if (cv)
  {
    auto *ca = static_cast<CvMaskShaderSpec::Attributes *>(mask.attrs.get());
    auto *fb = static_cast<FeedbackShaderSpec::Attributes *>(m_feedback_attrs.get());
    ca->screen_to_cam = fb->screen_to_cam;
    ca->channels = cv_slot->channels;
    input = cv_slot->texture->getTexID();
  }

  // mask_combine reads two earlier producers' targets, made this frame; anything else has no data.
  GLuint second = 0;
  if (mask.shader == MaskCombineShaderSpec::tag::Name)
  {
    const int self = int(&mask - m_masks.data());
    auto earlier = [&](const std::string &name)
    {
      const int i = maskIndex(name);
      return i >= 0 && i < self && m_masks[i].target ? m_masks[i].target->getTexID()
                                                     : m_absent_mask->getTexID();
    };
    input = earlier(names.combine_a);
    second = earlier(names.combine_b);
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
  m_feedback_quad->draw(GL_TRIANGLES);
}

bool cvglScene::flowWanted(const MaskNames &names) const
{
  const auto loop = m_drawables.find(object::Feedback);
  if (loop == m_drawables.end() || !loop->second.enabled)
    return false;
  const auto *fb = static_cast<const FeedbackShaderSpec::Attributes *>(m_feedback_attrs.get());
  const int motion = maskIndex(MotionShaderSpec::tag::Name);
  return fb->amt != 0.0f || (motion >= 0 && neededMasks(names)[motion]);
}

bool cvglScene::flowWanted() const
{
  return flowWanted(maskNames());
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
  const bool wanted = flowWanted() && !frame.empty();
  if (!wanted)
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
  glDisable(GL_BLEND); // pass 1's bind() turns it back on
  shader->use();
  m_shader_specs.at(FlowShaderSpec::tag::Name)->setupUniforms(shader, fl, RenderContext{});
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, prev.tex);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, cur.tex);
  m_feedback_quad->draw(GL_TRIANGLES);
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
  m_shader_specs[CvImageShaderSpec::tag::Name] = std::make_unique<CvImageShaderSpec>();
  m_shader_specs[FeedbackShaderSpec::tag::Name] = std::make_unique<FeedbackShaderSpec>();
  m_shader_specs[FlowShaderSpec::tag::Name] = std::make_unique<FlowShaderSpec>();
  m_shader_specs[LumakeyShaderSpec::tag::Name] = std::make_unique<LumakeyShaderSpec>();
  m_shader_specs[MotionShaderSpec::tag::Name] = std::make_unique<MotionShaderSpec>();
  m_shader_specs[CvMaskShaderSpec::tag::Name] = std::make_unique<CvMaskShaderSpec>();
  m_shader_specs[MaskCombineShaderSpec::tag::Name] = std::make_unique<MaskCombineShaderSpec>();
  m_shader_specs[CompositeShaderSpec::tag::Name] = std::make_unique<CompositeShaderSpec>();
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

void cvglScene::registerDrawable(const DrawableConfig &config)
{
  Drawable &d = m_drawables[config.name];
  d.name = config.name;
  d.osc_prefix = config.osc_prefix.empty() ? config.name : config.osc_prefix;
  d.enabled = config.enabled;
  d.is_static = config.is_static;
  d.draw_order = config.draw_order;
  d.shader_name = config.shader;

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
    m_cv_texes[n]; // slot made here; its texture on first upload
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

std::string cvglScene::resolveCvTex(const std::string &set_name) const
{
  if (set_name.compare(0, 3, "cv_") != 0)
    return "";
  const std::string name = set_name.substr(3);
  return m_cv_texes.count(name) ? name : "";
}

void cvglScene::setCvTexes(const CvTexMap &texes)
{
  GLint align = 4;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1); // rows are tightly packed, whatever the width
  for (auto &[name, slot] : m_cv_texes)
  {
    slot.channels = 0;
    auto it = texes.find(name);
    if (it == texes.end() || it->second.empty())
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

std::set<std::string> cvglScene::wantedCvTexes() const
{
  std::set<std::string> wanted;
  // Needed CV masks, with the loop on. The names are copied (and their lock released) before
  // m_cvimage_lock is taken: the two are never held together.
  const auto loop = m_drawables.find(object::Feedback);
  if (loop != m_drawables.end() && loop->second.enabled)
  {
    const std::vector<bool> needed = neededMasks(maskNames());
    for (size_t i = 0; i < m_masks.size(); ++i)
      if (needed[i] && m_masks[i].shader == CvMaskShaderSpec::tag::Name)
        wanted.insert(m_masks[i].name.substr(3));
  }
  std::lock_guard<std::mutex> lock(m_cvimage_lock);
  for (int i = 0; i < 4; ++i)
  {
    auto it = m_drawables.find(object::CvImage[i]);
    if (it == m_drawables.end() || !it->second.enabled)
      continue;
    const std::string known = resolveCvTex(m_cvimage_tex[i]);
    if (!known.empty())
      wanted.insert(known);
  }
  return wanted;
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


void cvglScene::updateFromAnalysis(const AnalysisResults &results, float resize_factor)
{
  clearDynamic();

  float half_w = results.data.halfW;
  float half_h = results.data.halfH;

  // Cache these for Lua geometry updates
  m_cached_half_w = half_w;
  m_cached_half_h = half_h;
  m_cached_resize_factor = resize_factor;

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
        "/" + prefix + "/enable", "Enable/disable " + prefix + ".",
        [this, name = obj_name]()
        {
          auto it = m_drawables.find(name);
          return it != m_drawables.end() && it->second.enabled;
        },
        [this, name = obj_name](bool v) { this->setEnabled(name, v); }));

    // Stacking order, on every drawable.
    final_params.push_back(param::Int(
        "/" + prefix + "/order", "Draw order of " + prefix + " (higher draws later, on top).",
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

    // Whether it goes through the feedback loop. The loop's own drawable is not routed into itself.
    if (obj_name != object::Feedback)
    {
      final_params.push_back(param::Int(
          "/" + prefix + "/feedback",
          "Route " + prefix + " while the loop is on: 0 screen, 1 loop, 2 both (screen under the loop).",
          [this, name = obj_name]()
          {
            auto it = m_drawables.find(name);
            return it == m_drawables.end() ? 0 : it->second.feedback;
          },
          [this, name = obj_name](int v)
          {
            auto it = m_drawables.find(name);
            if (it != m_drawables.end())
              it->second.feedback = std::clamp(v, 0, 2);
          },
          0.0f, 2.0f));
    }

    // The shader spec binds its parameters to this drawable's attribute block.
    if (m_shader_specs.count(drawable.shader_name))
    {
      const auto &spec = m_shader_specs.at(drawable.shader_name);
      for (auto &p : spec->bindParameters(*drawable.attributes))
      {
        p.address = "/" + prefix + "/" + p.address;
        final_params.push_back(std::move(p));
      }
    }
  }

  // Parameters that belong to the scene rather than to one drawable.
  if (m_feedback_attrs)
  {
    for (auto &p : m_shader_specs.at(FeedbackShaderSpec::tag::Name)->bindParameters(*m_feedback_attrs))
    {
      p.address = "/feedback/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  if (m_flow_attrs)
  {
    for (auto &p : m_shader_specs.at(FlowShaderSpec::tag::Name)->bindParameters(*m_flow_attrs))
    {
      p.address = "/flow/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  for (auto &m : m_masks)
  {
    for (auto &p : m_shader_specs.at(m.shader)->bindParameters(*m.attrs))
    {
      p.address = "/" + m.name + "/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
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
  auto nameParam = [this](const char *address, const char *description,
                          const std::vector<std::string> &choices, std::string MaskNames::*field)
  {
    return param::Choice(
        address, description, choices,
        [this, field]()
        {
          std::lock_guard<std::mutex> lock(m_mask_names_lock);
          return m_mask_names.*field;
        },
        [this, field](const std::string &v)
        {
          std::lock_guard<std::mutex> lock(m_mask_names_lock);
          m_mask_names.*field = v;
        });
  };
  final_params.push_back(nameParam("/feedback/pregain/mask",
                                   "Name of the mask on pregain (\"\" = none).", mask_choices,
                                   &MaskNames::pregain));
  final_params.push_back(nameParam("/feedback/fb/mask", "Name of the mask on fb (\"\" = none).",
                                   mask_choices, &MaskNames::fb));
  final_params.push_back(nameParam("/mask_combine/a",
                                   "Name of mask_combine's first mask (\"\" = none).",
                                   input_choices, &MaskNames::combine_a));
  final_params.push_back(nameParam("/mask_combine/b",
                                   "Name of mask_combine's second mask (\"\" = none).",
                                   input_choices, &MaskNames::combine_b));
  std::vector<std::string> cvimage_choices{""};
  for (const auto &n : m_cv_tex_names)
    cvimage_choices.push_back("cv_" + n);
  for (int i = 0; i < 4; ++i)
  {
    final_params.push_back(param::Choice(
        "/cvimage/" + std::to_string(i + 1) + "/tex",
        "Name of the CV tex cvimage " + std::to_string(i + 1) +
            " shows (cv_<name>: the active processor's; \"\" = none).",
        cvimage_choices,
        [this, i]()
        {
          std::lock_guard<std::mutex> lock(m_cvimage_lock);
          return m_cvimage_tex[i];
        },
        [this, i](const std::string &v)
        {
          std::lock_guard<std::mutex> lock(m_cvimage_lock);
          m_cvimage_tex[i] = v;
        }));
  }
  final_params.push_back(param::Float("/defect/line/width", "Line width for defects (pixels).",
                                      m_defect.line_width, 0.f, 10.f));
  final_params.push_back(param::Float("/defect/dot/radius", "Dot radius for defects (pixels).",
                                      m_defect.dot_radius, 0.f, 20.f));
  final_params.push_back(param::Float("/defect/min_depth", "Minimum depth threshold for defects.",
                                      m_defect.min_depth, 0.f, 20.f));

  // Lua Drawables
  final_params.push_back(param::Raw(
      "/lua_shape/points", "Set lua shape points (x1,y1,x2,y2,...).",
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
  final_params.push_back(param::Raw("/lua_bezier/resolution", "Set bezier curve resolution.",
                                    [this](const auto &v)
                                    {
                                      std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
                                      m_lua_bezier_resolution = v.getInt();
                                    }));

  final_params.push_back(param::Raw(
      "/lua_bezier/points", "Set lua bezier control points (x1,y1,x2,y2,...).",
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

