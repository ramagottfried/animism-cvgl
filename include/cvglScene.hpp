#pragma once

#include "Drawable.hpp"
#include "IControllable.hpp"
#include "ShaderSpec.hpp"
#include "cv/CvTexSet.hpp"
#include "cvglAnalysisData.hpp"
#include "cvglContourGeometryExtractor.h"
#include "cvglFramebuffer.hpp"
#include "cvglRenderer.hpp"
#include "cvglShader.hpp"
#include "cvglStandardObject.h"
#include "cvglTexture.hpp"
#include <map>
#include <memory>
#include <mutex>
#include <opencv2/opencv.hpp>
#include <opencv2/video/tracking.hpp>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

/**
 * @class cvglScene
// Hidden Lines
 */
class cvglScene : public IControllable
{
public:
  // --- Naming Authority for Scene Objects ---
  struct object
  {
    static constexpr const char *Frame = "frame";
    static constexpr const char *CvImage[4] = {"cvimage_1", "cvimage_2", "cvimage_3", "cvimage_4"};
    static constexpr const char *TexturedContour = "textured_contour";
    static constexpr const char *AutoContour = "auto_contour";
    static constexpr const char *AutoHull = "auto_hull";
    static constexpr const char *AutoHullFilled = "auto_hull_filled";
    static constexpr const char *AutoMinRect = "auto_min_rect";
    static constexpr const char *LuaShape = "lua_shape";
    static constexpr const char *LuaBezier = "lua_bezier";
    static constexpr const char *DefectLines = "defect_lines";
    static constexpr const char *DefectDots = "defect_dots";
    static constexpr const char *Feedback = "feedback";
  };

  cvglScene() = default;

  bool init(const std::string &shader_dir_path);

  // The caller has bound and cleared the default framebuffer. With the Feedback drawable enabled
  // and targets non-null the frame is drawn in three passes (layer, feedback, screen); otherwise
  // straight to the screen and no target is touched. dt is the seconds since the last render.
  void render(const glm::mat4 &transform, float aspectRatio, int windowHeight,
              cvglFeedbackTargets *targets, float dt);

  // The texture the screen pass last read (fb[n]); 0 until the loop has run.
  GLuint feedbackTexture() const;

  // A new camera frame, captured at captureSeconds (BGR or single-channel 8-bit, as setTexture
  // takes). Feeds the flow pass when flowWanted(), otherwise makes flow forget its frames. Call
  // from the GL thread before render.
  void newCameraFrame(const cv::UMat &frame, double captureSeconds);

  // The flow field texture (RG16F, camera texcoords per second); 0 until flow has allocated it.
  GLuint flowFieldTexture() const;

  // The named mask's target (RG8: R value, G coverage); 0 for an unknown name or before its pass
  // has first run.
  GLuint maskTexture(const std::string &name) const;

  std::vector<Parameter> getParameters() override;

  // --- Drawable Management ---
  void registerDrawable(const DrawableConfig &config);

  // --- Property Setters ---
  void setEnabled(const std::string &name, bool is_enabled);

  void setTexture(const std::string &name, const cv::Mat &mat);

  // --- CV texes (the cvimage layers) ---
  // The tex names the CV side may publish, without "cv_". Call after init() (it reads the cvmask
  // spec) and before getParameters(), which reads them for the /cvimage/N/tex and mask choices.
  // Each name also becomes a cv_<name> mask, first in the table, in the order given.
  void setCvTexNames(std::vector<std::string> names);
  // The latest set (GL thread): uploads each tex once, however many layers name it, and marks every
  // known name the set lacks as absent.
  void setCvTexes(const CvTexMap &texes);
  // The known tex names (no "cv_") that enabled cvimage layers name, plus, with the loop enabled,
  // each CV mask that is needed.
  std::set<std::string> wantedCvTexes() const;

  // --- High-Level Updaters ---
  void updateFromAnalysis(const AnalysisResults &results, float resize_factor);
  void uploadAllStatic();
  void uploadAllDynamic();

  void clearDynamic() const;

  void updateGeometry(const std::string &name,
                      const std::vector<std::vector<cv::Point2f>> &polygons, float half_w,
                      float half_h, float resize_factor, bool closed = true);
  void updateWithQuad(const std::string &name, const cv::Rect2f &normalized_rect,
                      const cv::Rect2f &tex_coords = cv::Rect2f(0.f, 0.f, 1.f, 1.f));
  void updateWithBezier(const std::string &name, const std::vector<cv::Point2f> &control_points,
                        int resolution, float half_w, float half_h, float resize_factor);

private:
  void defineShaderSpecs();
  bool loadShaders(const std::string &shader_dir_path);
  void sortDrawables();

  std::unique_ptr<cvglRenderer> m_renderer;

  std::unordered_map<std::string, std::unique_ptr<ShaderSpec>> m_shader_specs;
  std::unordered_map<std::string, std::unique_ptr<cvglShader>> m_shaders;

  std::unordered_map<std::string, Drawable> m_drawables;
  std::vector<const Drawable *> m_draw_order_cache;
  std::vector<const Drawable *> m_pass_list; // scratch: one pass's drawables
  bool m_draw_order_dirty = true;

  // Cached render context from last updateFromAnalysis
  float m_cached_half_w = 1.0f;
  float m_cached_half_h = 1.0f;
  float m_cached_resize_factor = 1.0f;


  cvglContourGeometryExtractor m_geometry_extractor;

  // The loop's accumulate pass: its attributes (the /feedback/ parameters) and a fullscreen quad.
  std::unique_ptr<ShaderSpec::Attributes> m_feedback_attrs;
  std::unique_ptr<cvglStandardObject> m_feedback_quad;
  bool m_feedback_was_active = false;

  // GPU flow on camera frames, feeding the loop's displace. The /flow/ parameters live in
  // m_flow_attrs; the targets are made when a frame arrives, sized by it.
  std::unique_ptr<ShaderSpec::Attributes> m_flow_attrs;
  std::unique_ptr<cvglFlowTargets> m_flow;
  cv::Ptr<cv::DISOpticalFlow> m_dis; // method 2, created on first use
  bool m_flow_pending = false; // a frame arrived that render has not consumed
  bool m_field_valid = false;  // the field holds a result
  double m_field_time = 0.0;   // scene time the field was written
  double m_scene_time = 0.0;   // dt summed on every render call
  void forgetFlow();
  void runFlowPass();
  // The mask names set on the scene.
  struct MaskNames
  {
    std::string pregain, fb, combine_a, combine_b;
  };

  // The loop is on and displace/amt is not 0 or motion is needed (see neededMasks).
  bool flowWanted() const;
  bool flowWanted(const MaskNames &names) const;

  // A mask producer: its shader, attributes (the /<name>/ parameters) and the RG8 target it draws
  // into, at the loop layer's size. The target is made when the pass first runs.
  struct MaskProducer
  {
    std::string name;   // the mask name: a producer's own, or cv_<tex name>
    std::string shader; // the shader spec it runs: its own name, or cvmask for a CV entry
    std::unique_ptr<ShaderSpec::Attributes> attrs;
    std::unique_ptr<cvglFramebuffer> target;
  };
  // In execution order: a producer reads only the masks before it.
  std::vector<MaskProducer> m_masks;
  std::unique_ptr<cvglFramebuffer> m_absent_mask; // 1x1 RG8 holding (1, 0): no data
  // The mask names on pregain, fb and mask_combine's two inputs: written by their parameters on any
  // thread, read on the GL thread. A name nothing was made for (or, for an input of mask_combine,
  // not earlier in the table) is warned about once per address and name.
  mutable std::mutex m_mask_names_lock;
  MaskNames m_mask_names;
  std::set<std::string> m_mask_warned;
  MaskNames maskNames() const; // a copy, under the lock
  MaskProducer *findMask(const std::string &name);
  const MaskProducer *findMask(const std::string &name) const;
  int maskIndex(const std::string &name) const; // index in m_masks, -1 if none
  // Which producers run this frame, by index in m_masks: those named by pregain or fb, and those
  // a needed producer reads.
  std::vector<bool> neededMasks(const MaskNames &names) const;
  void runMaskPass(MaskProducer &mask, const MaskNames &names, cvglFeedbackTargets &targets,
                   bool mapped, bool fresh);

  // CV texes: the known names, a scene-owned texture for each and the channel count of its latest
  // upload (0 = absent from the latest set).
  struct CvTexSlot
  {
    std::unique_ptr<cvglTexture> texture;
    int channels = 0;
  };
  std::vector<std::string> m_cv_tex_names;
  std::map<std::string, CvTexSlot> m_cv_texes;
  // Each cvimage layer's tex name as set (`cv_<name>` or ""): written by /cvimage/N/tex on any
  // thread, read on the GL thread.
  mutable std::mutex m_cvimage_lock;
  std::string m_cvimage_tex[4] = {"cv_display", "", "", ""};
  // The known name a layer's setting means ("" when none): "cv_" + a known name.
  std::string resolveCvTex(const std::string &set_name) const;

  // Defect parameters
  DefectStyle m_defect;

  // Pending Lua geometry state
  std::vector<cv::Point2f> m_lua_shape_points;
  std::vector<cv::Point2f> m_lua_bezier_points;
  int m_lua_bezier_resolution = 32;
  bool m_lua_shape_dirty = false;
  bool m_lua_bezier_dirty = false;
  std::mutex m_lua_geometry_lock; // Protects Lua geometry state

public:
  // Apply any pending Lua geometry updates (call from render thread)
  void applyLuaGeometry();
};