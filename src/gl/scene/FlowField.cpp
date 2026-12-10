#include "gl/scene/FlowField.hpp"
#include "gl/FillMesh.hpp"
#include "gl/Shader.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include <algorithm>

using scene_plan::RenderInfo;

void FlowField::init(const ShaderSpec &spec)
{
  m_spec = &spec;
  m_attrs = spec.createAttributes();
}

std::vector<Parameter> FlowField::parameters()
{
  std::vector<Parameter> out;
  if (m_attrs)
  {
    for (auto &p : m_spec->bindParameters(*m_attrs))
    {
      p.address = "/gl/flow/" + p.address;
      out.push_back(std::move(p));
    }
  }
  return out;
}

GLuint FlowField::fieldTexture() const
{
  return m_targets ? m_targets->field().getTexID() : 0;
}

float FlowField::aspect() const
{
  return m_targets ? float(m_targets->width()) / float(m_targets->height()) : 1.0f;
}

// Frames and field both: a later pair must not span frames flow did not see.
void FlowField::forget()
{
  if (m_targets)
    m_targets->forget();
  m_pending = false;
  m_field_valid = false;
}

void FlowField::forgetField()
{
  m_field_valid = false;
}

bool FlowField::fresh(const RenderInfo &info) const
{
  return m_field_valid && info.scene_time - m_field_time <= 1.0;
}

void FlowField::newCameraFrame(const cv::UMat &frame, double captureSeconds)
{
  auto *fl = static_cast<FlowShaderSpec::Attributes *>(m_attrs.get());
  if (frame.empty())
  {
    forget();
    return;
  }

  // Flow size: height capped at the frame's own, width to its aspect.
  const int fh = std::max(1, std::min(fl->height, frame.rows));
  const int fw = std::max(1, int(std::lround(double(frame.cols) * fh / frame.rows)));
  if (!m_targets || m_targets->width() != fw || m_targets->height() != fh)
  {
    m_targets = std::make_unique<FlowTargets>(fw, fh); // forgets the pair and the field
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
    forget();
    return;
  }

  m_targets->swap(); // textures travel with their times and valid flags
  m_targets->upload(grey.ptr());
  m_targets->cur().time = captureSeconds;
  m_targets->cur().valid = true;
  m_targets->cur().grey = grey; // fresh allocation above, not aliased
  m_pending = true;
}

// Consumes a pending frame: a field from it and the one before, when both are there and close
// enough in time.
void FlowField::run(Shader *shader, const RenderInfo &info)
{
  if (!m_pending)
    return;
  m_pending = false;
  auto &cur = m_targets->cur();
  auto &prev = m_targets->prev();
  const double interval = cur.time - prev.time;
  if (!cur.valid || !prev.valid || !(interval > 0.0) || interval > 1.0)
    return;

  auto *fl = static_cast<FlowShaderSpec::Attributes *>(m_attrs.get());
  fl->interval = float(interval);

  if (fl->method == 2)
  {
    if (m_dis.empty())
      m_dis = cv::DISOpticalFlow::create(cv::DISOpticalFlow::PRESET_ULTRAFAST);
    // A fresh Mat each call: a non-empty one of the right size would be taken as initial flow.
    cv::Mat flow;
    m_dis->calc(prev.grey, cur.grey, flow); // CV_32FC2, pixels between the frames, +y down
    const int w = m_targets->width(), h = m_targets->height();
    // Field units: camera texcoords per second.
    cv::multiply(flow, cv::Scalar(1.0 / (w * interval), 1.0 / (h * interval)), flow);
    if (flow.type() != CV_32FC2 || flow.cols != w || flow.rows != h || !flow.isContinuous())
      return;
    GLint align = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_targets->field().getTexID());
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RG, GL_FLOAT, flow.ptr());
    glBindTexture(GL_TEXTURE_2D, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, align);
    m_field_valid = true;
    m_field_time = info.scene_time;
    return;
  }

  m_targets->field().bind();
  glDisable(GL_BLEND); // the next target's bind() turns it back on
  shader->use();
  m_spec->setupUniforms(shader, fl, RenderContext{});
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, prev.tex);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, cur.tex);
  info.quad.draw(GL_TRIANGLES);
  glActiveTexture(GL_TEXTURE0);
  m_field_valid = true;
  m_field_time = info.scene_time;
}
