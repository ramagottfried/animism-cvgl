#pragma once

#include "cvglObjectBase.h" // The abstract base class for all renderable meshes
#include "cvglTexture.hpp"
#include "cvglShader.hpp"
#include <glm/glm.hpp>
#include <opencv2/opencv.hpp>
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>

// Defines the rendering style for standard objects (lines vs. filled polygons)
enum class DrawingStyle {
    FILLED,
    LINE
};

// A struct holding all state for a single renderable entity.
struct Drawable {
    std::string name;
    std::unique_ptr<cvglObjectBase> mesh; // Polymorphic pointer to the mesh object
    std::unique_ptr<cvglTexture> texture;
    bool enabled = false;
    std::vector<float> color;
    float line_width = 1.0f;
    GLenum draw_mode = GL_TRIANGLES;
    DrawingStyle style;
    bool is_static = false;
    int draw_order = 0;
    std::string shader_name;

    // The mesh is initialized to nullptr and created by the renderer's factory method.
    Drawable() : mesh(nullptr), texture(std::make_unique<cvglTexture>()) {}
};

class cvglRenderer {
public:
    // --- Core Lifecycle ---
    bool init(const std::string& shader_dir_path);
    void draw(const glm::mat4& transform, float aspectRatio, int windowHeight);
    void clearDynamic() const;
    void uploadAllDynamic();

    // --- Shader Management ---
    void registerShader(const std::string& name, std::unique_ptr<cvglShader> shader);
    cvglShader* getShader(const std::string& name);

    // --- Drawable Management ---
    void registerDrawable(
        const std::string& name,
        DrawingStyle style,
        const std::vector<float>& default_color,
        bool enabled_by_default = false,
        bool is_static = false,
        int draw_order = 0,
        const std::string& shader_name = ""
    );

    // --- Property Setters ---
    void setEnabled(const std::string& name, bool is_enabled);
    void setColor(const std::string& name, const std::vector<float>& color);
    void setLineWidth(const std::string& name, float width);
    void setTexture(const std::string& name, const cv::Mat& mat);
    void setStyle(const std::string& name, const DrawingStyle style);

    // --- Geometry Updaters ---

    // For pixel-space data from C++ analysis (e.g., OpenCV contours)
    void update(
        const std::string& name,
        const std::vector<cv::Point2f>& points,
        float half_w,
        float half_h,
        float resize_factor,
        bool closed
    );

    // Overload for cv::Mat that delegates to the vector version
    void update(
        const std::string& name,
        const cv::Mat& points,
        float half_w,
        float half_h,
        float resize_factor,
        bool closed
    );

    // For pre-converted NDC data (the "base" updater for standard objects)
    void updateNormalized(
        const std::string& name,
        const std::vector<cv::Point2f>& ndc_points,
        bool closed
    );

    // For high-performance thick lines using the vertex extrusion shader
    void updateWithThickLine(
        const std::string& name,
        const std::vector<cv::Point2f>& ndc_points,
        bool closed
    );

    // For Lua-driven Bezier curves (delegates to updateNormalized)
    void updateWithBezier(
        const std::string& name,
        const std::vector<cv::Point2f>& control_points,
        int resolution
    );

    // For drawing textured quads (delegates to cvglStandardObject)
    void updateWithQuad(
        const std::string& name,
        const cv::Rect2f& normalized_rect,
        const cv::Rect2f& tex_coords = cv::Rect2f(0.f, 0.f, 1.f, 1.f)
    );

private:
    void sortDrawables();

    std::unordered_map<std::string, std::unique_ptr<cvglShader>> m_shaders;
    std::unordered_map<std::string, Drawable> m_drawables;

    // Cache for sorted drawables to avoid re-sorting every frame
    std::vector<const Drawable*> m_draw_order_cache;
    bool m_draw_order_dirty = false;
};
