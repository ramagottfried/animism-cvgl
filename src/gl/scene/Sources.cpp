#include "gl/scene/Sources.hpp"
#include "params/ParameterHelpers.hpp"
#include <algorithm>
#include <iostream>

using scene_plan::TexRef;

namespace
{
// A camera-space image is read through its source's placement; an unplaced source has no data.
TexRef placedTex(const std::optional<Transform2D> &toScreen, glm::vec4 area, int channels,
                 GLuint id)
{
  TexRef r;
  if (!toScreen)
    return r;
  r.channels = channels;
  r.id = id;
  r.map = toScreen->sampleMatrix();
  r.bounds = visibleBounds(*toScreen, area);
  return r;
}
} // namespace

void Sources::setCvTexNames(std::vector<std::string> names)
{
  m_cv_tex_names = std::move(names);
  for (const auto &n : m_cv_tex_names)
    m_cv_textures[n]; // slot made here; its texture on first upload
}

void Sources::setCvTextures(const CvTexMap &textures)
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

void Sources::setCameraCount(int n)
{
  m_camera_slots.clear();
  m_camera_slots.resize(std::max(n, 0));
  std::lock_guard<std::mutex> lock(m_placement_lock);
  m_placements.assign(m_camera_slots.size(), Placement{});
}

void Sources::setAnalysisCamera(int camera_id, glm::ivec2 size)
{
  m_analysis_camera = camera_id;
  m_analysis_size = size;
}

Sources::Placement Sources::placementOf(int camera_id) const
{
  std::lock_guard<std::mutex> lock(m_placement_lock);
  return camera_id >= 0 && camera_id < int(m_placements.size()) ? m_placements[camera_id]
                                                                : Placement{};
}

int Sources::cameraIndex(const std::string &name)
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

void Sources::uploadSlot(CameraSlot &slot, const cv::Mat &frame)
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

void Sources::setAnalysisFrame(const cv::Mat &frame)
{
  uploadSlot(m_display_slot, frame);
}

void Sources::setCameraFrame(int id, const cv::Mat &frame)
{
  if (id >= 0 && id < int(m_camera_slots.size()))
    uploadSlot(m_camera_slots[id], frame);
}

void Sources::place(glm::ivec2 screen_size)
{
  // Each source's map to the screen: the analysed one, and camera_<n> from its slot's frame. One
  // placementOf call per source gives the transform and the area copy, so the two agree for the
  // whole render even if OSC changes the area meanwhile.
  const glm::vec2 screen(screen_size);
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
    m_vel_to_screen =
        glm::mat2(m_analysis_to_screen->scale.x, 0, 0, -m_analysis_to_screen->scale.y);
}

TexRef Sources::cvTex(const std::string &name) const
{
  const auto it = m_cv_textures.find(name);
  if (it == m_cv_textures.end() || !it->second.texture || it->second.channels <= 0)
    return {};
  return placedTex(m_analysis_to_screen, m_analysis_area, it->second.channels,
                   it->second.texture->getTexID());
}

TexRef Sources::cameraTex(int index) const
{
  if (index >= int(m_camera_slots.size()))
    return {};
  const CameraSlot &cam = index < 0 ? m_display_slot : m_camera_slots[index];
  if (!cam.texture || cam.channels <= 0)
    return {};
  if (index < 0)
    return placedTex(m_analysis_to_screen, m_analysis_area, cam.channels, cam.texture->getTexID());
  if (index < int(m_camera_to_screen.size()))
    return placedTex(m_camera_to_screen[index], m_camera_areas[index], cam.channels,
                     cam.texture->getTexID());
  return {};
}

std::vector<Parameter> Sources::parameters()
{
  std::vector<Parameter> out;
  // Where each camera's picture sits in the screen: its area, and the fit inside it.
  for (int id = 0; id < int(m_camera_slots.size()); ++id)
  {
    const std::string base = "/video/" + std::to_string(id);
    out.push_back(param::Choice(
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
            std::cerr << "\033[1;33m[Scene] " << address << ": '" << v
                      << "' is not fit or fill; unchanged\033[0m" << std::endl;
            return;
          }
          std::lock_guard<std::mutex> lock(m_placement_lock);
          if (id < int(m_placements.size()))
            m_placements[id].fit = v == "fill" ? Fit::Fill : Fit::Fit;
        }));
    out.push_back(param::FloatArray(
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
            std::cerr << "\033[1;33m[Scene] " << address << ": '" << text
                      << "' is not x y w h with w and h above 0; unchanged\033[0m" << std::endl;
            return;
          }
          std::lock_guard<std::mutex> lock(m_placement_lock);
          if (id < int(m_placements.size()))
            m_placements[id].area = glm::vec4(values[0], values[1], values[2], values[3]);
        },
        0.0f, 1.0f));
  }
  return out;
}
