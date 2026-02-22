#pragma once

#include "Drawable.hpp"
#include "IControllable.hpp"
#include "ShaderSpec.hpp"
#include "cvglAnalysisData.hpp"
#include "cvglRenderer.hpp"
#include "cvglShader.hpp"
#include <memory>
#include <mutex>
#include <opencv2/opencv.hpp>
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
    static constexpr const char *Mask = "mask";
    static constexpr const char *TexturedContour = "textured_contour";
    static constexpr const char *AutoContour = "auto_contour";
    static constexpr const char *AutoHull = "auto_hull";
    static constexpr const char *AutoHullFilled = "auto_hull_filled";
    static constexpr const char *AutoMinRect = "auto_min_rect";
    static constexpr const char *LuaShape = "lua_shape";
    static constexpr const char *LuaBezier = "lua_bezier";
    static constexpr const char *Defects = "defects";

  };

  cvglScene() = default;

  bool init(const std::string &shader_dir_path);

  void render(const glm::mat4 &transform, float aspectRatio, int windowHeight);

  std::vector<Parameter> getParameters() override;

  // --- Drawable Management ---
  void registerDrawable(const std::string &name, DrawingStyle style, const std::string &shader_name,
                        const std::vector<float> &default_color = {1, 1, 1, 1},
                        bool enabled_by_default = false, bool is_static = false,
                        int draw_order = 0);

  // --- Property Setters ---
  void setEnabled(const std::string &name, bool is_enabled);
  void setColor(const std::string &name, const std::vector<float> &color);
  void setLineWidth(const std::string &name, float width);
  float getMaskInvert() const; // Query current mask invert state
  bool isMaskEnabled() const;  // Query if mask is enabled

  void setTexture(const std::string &name, const cv::Mat &mat);

  // --- High-Level Updaters ---
  void updateFromAnalysis(const AnalysisResults &results, float resize_factor);
  void uploadAllStatic();
  void uploadAllDynamic();

  void clearDynamic() const;

  void updateGeometry(const std::string &name,
                      const std::vector<std::vector<cv::Point2f>> &polygons, float half_w,
                      float half_h, float resize_factor, bool closed = false);
  void updateGeometry(const std::string &name,
                      const std::vector<cv::Mat> &polygons, float half_w,
                      float half_h, float resize_factor, bool closed = false);
  void updateGeometry(const std::string &name,
                      const std::vector<cv::RotatedRect> &rects, float half_w,
                      float half_h, float resize_factor);
  void updateGeometry(const std::string &name,
                      const std::vector<cv::Mat> &all_contours, 
                      const std::vector<std::vector<cv::Vec4i>>& defects,
                      const std::vector<int>& contour_idx,
                      float half_w, float half_h, float resize_factor);
  void updateGeometry(const std::string &name,
                      const std::vector<cv::Mat> &all_contours, 
                      const std::vector<int>& contour_idx,
                      float half_w, float half_h, float resize_factor, bool closed);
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
  bool m_draw_order_dirty = true;

  // Cached render context from last updateFromAnalysis
  float m_cached_half_w = 1.0f;
  float m_cached_half_h = 1.0f;
  float m_cached_resize_factor = 1.0f;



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