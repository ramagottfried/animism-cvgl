#pragma once

#include "cv/AnalysisData.hpp"
#include "gl/Texture.hpp"
#include "gl/Transform2D.hpp"
#include "gl/scene/ScenePlan.hpp"
#include "params/IControllable.hpp"
#include <map>
#include <memory>
#include <mutex>
#include <opencv2/opencv.hpp>
#include <optional>
#include <string>
#include <vector>

// The scene's camera-space images and where each sits on the screen: the CV textures, the analysed
// frame (the `camera` tex), each camera's newest frame (camera_<n>), and each camera's placement,
// set by /video/<n>/fit and /video/<n>/area. Owned by Scene. GL thread, except the /video/
// parameters, whose getters and setters take the placement lock on any thread.
class Sources
{
public:
  // --- Setup: after Scene::init, before Scene::getParameters ---
  // The tex names the CV side may publish, without "cv_": a slot for each.
  void setCvTexNames(std::vector<std::string> names);
  const std::vector<std::string> &cvTexNames() const
  {
    return m_cv_tex_names;
  }
  // A known CV tex name (no "cv_").
  bool hasCvTex(const std::string &name) const
  {
    return m_cv_textures.count(name) > 0;
  }
  // The number of configured cameras: makes the camera_<n> slots and their placements.
  void setCameraCount(int n);
  int cameraCount() const
  {
    return int(m_camera_slots.size());
  }
  // /video/<n>/fit and /video/<n>/area for each camera; none before setCameraCount.
  std::vector<Parameter> parameters();
  // n in camera_<n>, -1 when the name is not exactly that (nothing is parsed: camera_01 is
  // unknown); the count is not checked.
  static int cameraIndex(const std::string &name);

  // --- Images (GL thread) ---
  // The latest CV set: uploads each tex once and marks every known name the set lacks as absent.
  void setCvTextures(const CvTexMap &textures);
  // The analysed source's camera and the analysis frame's size; a zero component: unplaced.
  void setAnalysisCamera(int camera_id, glm::ivec2 size);
  // The analysed frame and camera id's newest. BGR or single-channel 8-bit; an empty Mat, or
  // another channel count, leaves the tex with no data.
  void setAnalysisFrame(const cv::Mat &frame);
  void setCameraFrame(int id, const cv::Mat &frame);
  // The analysed frame's texture; 0 until a frame has made it.
  GLuint analysisFrameTexture() const
  {
    return m_display_slot.texture ? m_display_slot.texture->getTexID() : 0;
  }

  // --- Each render ---
  // Each source's map to the screen for this render, from its placement, the screen's size and its
  // image's size.
  void place(glm::ivec2 screen_size);
  // As of the last place(): the analysed source's camera 0-1 -> screen 0-1 map (nullopt:
  // unplaced), the area it was made from, and camera-space velocity -> screen-space.
  const std::optional<Transform2D> &analysisToScreen() const
  {
    return m_analysis_to_screen;
  }
  glm::vec4 analysisArea() const
  {
    return m_analysis_area;
  }
  glm::mat2 velToScreen() const
  {
    return m_vel_to_screen;
  }
  // setAnalysisCamera's size.
  glm::ivec2 analysisSize() const
  {
    return m_analysis_size;
  }
  // A CV tex (no "cv_"), or a camera (-1: the analysed frame, else camera_<n>), as a reader samples
  // it through its source's placement: channels 0 when the name is unknown, the tex has no data or
  // its source is unplaced.
  scene_plan::TexRef cvTex(const std::string &name) const;
  scene_plan::TexRef cameraTex(int index) const;

private:
  // Each source's placement: set by /video/<id>/fit and /video/<id>/area (any thread, under
  // m_placement_lock) and read by render.
  struct Placement
  {
    Fit fit = Fit::Fit;
    glm::vec4 area{0.0f, 0.0f, 1.0f, 1.0f}; // x, y, w, h in screen 0-1, top-left origin
  };
  mutable std::mutex m_placement_lock;
  std::vector<Placement> m_placements;        // by camera id
  Placement placementOf(int camera_id) const; // the default for an id with no entry
  // The analysed source, set by setAnalysisCamera (GL thread) and placed in every render. A
  // camera-space image is read through the placement of the source it came from.
  int m_analysis_camera = -1;
  glm::ivec2 m_analysis_size{0, 0};
  // This render's maps, set by place(). Each area is the copy its transform was made
  // from: OSC can change a placement mid-render, so every reader in one render uses the copy.
  std::optional<Transform2D> m_analysis_to_screen; // nullopt: unplaced
  glm::vec4 m_analysis_area{0.0f, 0.0f, 1.0f, 1.0f};
  std::vector<std::optional<Transform2D>> m_camera_to_screen; // by camera id: camera_<n>'s
  std::vector<glm::vec4> m_camera_areas;                      // by camera id
  // Camera-space velocity -> screen-space, from the analysis camera's map.
  glm::mat2 m_vel_to_screen{1.0f};

  // CV textures: the known names, a scene-owned texture for each and the channel count of its
  // latest upload (0 = absent from the latest set).
  struct CvTexSlot
  {
    std::unique_ptr<Texture> texture;
    int channels = 0;
  };
  std::vector<std::string> m_cv_tex_names;
  std::map<std::string, CvTexSlot> m_cv_textures;
  // Camera textures: the analysed frame, and each camera's newest. channels is that of the latest
  // upload (0 = no data).
  struct CameraSlot
  {
    std::unique_ptr<Texture> texture;
    int channels = 0;
    glm::ivec2 size{0, 0}; // of the latest upload
  };
  CameraSlot m_display_slot;
  std::vector<CameraSlot> m_camera_slots;
  static void uploadSlot(CameraSlot &slot, const cv::Mat &frame);
};
