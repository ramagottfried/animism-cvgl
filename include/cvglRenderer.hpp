#pragma once

#include "cvglObject.hpp"
#include "cvglTexture.hpp"
#include "cvglShader.hpp"
#include "cvglHelperFunctions.hpp"
#include "cvglConversions.hpp"

#include <string>
#include <vector>
#include <unordered_map>
#include <memory>

// The DrawingStyle enum remains, as it's fundamental to the renderer's purpose.
enum class DrawingStyle {
    FILLED,
    LINE
};

struct Drawable {
    std::unique_ptr<cvglObject> mesh;
    std::unique_ptr<cvglTexture> texture;
    bool enabled = false;
    std::vector<float> color;
    float line_width = 1.0f;
    GLenum draw_mode = GL_TRIANGLES;
    DrawingStyle style;
    bool is_static = false;
    int draw_order = 0;

    // Add the name here for easier sorting/debugging
    std::string name;

    Drawable() : mesh(std::make_unique<cvglObject>()), texture(std::make_unique<cvglTexture>()) {}
};

class cvglRenderer {
public:

    void registerDrawable(
        const std::string& name,
        DrawingStyle style,
        const std::vector<float>& default_color,
        bool enabled_by_default = false,
        bool is_static = false,
        int draw_order = 0
    );

    void setEnabled(const std::string& name, bool is_enabled);
    void setColor(const std::string& name, const std::vector<float>& color);
    void setLineWidth(const std::string& name, float width);
    void setTexture(const std::string& name, const cv::Mat& mat);
    void setStyle(const std::string& name, const DrawingStyle style);

    void update(
        const std::string& name,
        const cv::Mat& points,
        float half_w,
        float half_h,
        float resize_factor,
        float aspect_ratio
    );

    void update(
        const std::string& name,
        const std::vector<cv::Point2f>& points,
        float half_w,
        float half_h,
        float resize_factor,
        float aspect_ratio
    );

    void update(const std::string& name, const std::vector<cvglVertex>& vertices);

    // An overload for points that are already in normalized [-1, 1] space.
    void updateNormalized(
        const std::string& name,
        const cv::Mat& points,
        float aspect_ratio
    );

    void updateNormalized(
        const std::string& name,
        const std::vector<cv::Point2f>& normalized_points,
        float half_w, float half_h, float resize_factor, float aspect_ratio);

    void updateWithQuad(
            const std::string& name,
            const cv::Rect2f& normalized_rect,
            const cv::Rect2f& tex_coords = cv::Rect2f(0.f, 0.f, 1.f, 1.f)
    );

    void updateWithBezier(
        const std::string& name,
        const std::vector<cv::Point2f>& control_points,
        int resolution,
        float half_w,
        float half_h,
        float resize_factor,
        float aspect_ratio
    );

    void draw(cvglShader& shader, const glm::mat4& transform);

    // Utility to clear all meshes, useful at the start of a frame.
    void clearDynamic();

private:
    void sortDrawables();

    std::vector<Drawable*> m_draw_order_cache;
    std::unordered_map<std::string, Drawable> m_drawables;
    bool m_draw_order_dirty = false;

};
