#include "gl/scene/Scene.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include <algorithm>

void Scene::setCvTexNames(std::vector<std::string> names)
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

void Scene::setCvTextures(const CvTexMap &textures)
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
      slot.texture = std::make_unique<Texture>();
    cv::Mat m = it->second.getMat(cv::ACCESS_READ);
    if (ch == 1)
      slot.texture->setTextureBW(m);
    else
      slot.texture->setTexture(m);
    slot.channels = ch;
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, align);
}

void Scene::setCameraCount(int n)
{
  m_camera_slots.clear();
  m_camera_slots.resize(std::max(n, 0));
  std::lock_guard<std::mutex> lock(m_placement_lock);
  m_placements.assign(m_camera_slots.size(), Placement{});
}

void Scene::setAnalysisCamera(int camera_id, glm::ivec2 size)
{
  m_analysis_camera = camera_id;
  m_analysis_size = size;
}

Scene::Placement Scene::placementOf(int camera_id) const
{
  std::lock_guard<std::mutex> lock(m_placement_lock);
  return camera_id >= 0 && camera_id < int(m_placements.size()) ? m_placements[camera_id]
                                                                : Placement{};
}

int Scene::cameraIndex(const std::string &name)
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

void Scene::uploadSlot(CameraSlot &slot, const cv::Mat &frame)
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
    slot.texture = std::make_unique<Texture>();
  if (ch == 1)
    slot.texture->setTextureBW(m);
  else
    slot.texture->setTexture(m);
  slot.channels = ch;
  slot.size = glm::ivec2(m.cols, m.rows);
  glPixelStorei(GL_UNPACK_ALIGNMENT, align);
}

void Scene::setAnalysisFrame(const cv::Mat &frame)
{
  uploadSlot(m_display_slot, frame);
  if (m_display_slot.texture)
    m_drawables.at(object::Frame).external_texture = m_display_slot.texture->getTexID();
}

void Scene::setCameraFrame(int id, const cv::Mat &frame)
{
  if (id >= 0 && id < int(m_camera_slots.size()))
    uploadSlot(m_camera_slots[id], frame);
}
