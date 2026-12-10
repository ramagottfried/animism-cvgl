#include "gl/scene/Scene.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include <algorithm>

GLuint Scene::flowFieldTexture() const
{
  return m_flow ? m_flow->field().getTexID() : 0;
}

// Frames and field both: a later pair must not span frames flow did not see.
void Scene::forgetFlow()
{
  if (m_flow)
    m_flow->forget();
  m_flow_pending = false;
  m_field_valid = false;
}

void Scene::newCameraFrame(const cv::UMat &frame, double captureSeconds)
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
    m_flow = std::make_unique<FlowTargets>(fw, fh); // forgets the pair and the field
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
void Scene::runFlowPass()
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

  Shader *shader = m_renderer->getShader(FlowShaderSpec::tag::Name);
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
