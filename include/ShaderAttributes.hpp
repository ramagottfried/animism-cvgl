#pragma once

#include <glm/glm.hpp>
#include <vector>

/**
 * @brief Base struct for all shader-specific uniform data.
 *
 * This allows us to store different attribute sets polymorphically in the Drawable.
 */
struct ShaderAttributes {
    std::string name;
    virtual ~ShaderAttributes() = default;
};

struct SolidColorAttributes : public ShaderAttributes {
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
};

struct ThickLineAttributes : public ShaderAttributes {
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float width = 1.0f;
};

struct ScreenAttributes : public ShaderAttributes {
    bool is_video_frame = true;
    float contrast = 1.f;
    float brightness = 0.f;
    float saturation = 1.f;
    float gamma = 1.f;
    glm::vec4 vignette_xyr_aspect{0.0f};
    float vignette_fadeSize = 0.5f;
    glm::vec2 drawRange_y{0.0f, 1.0f};
    glm::vec2 drawRange_x{0.0f, 1.0f};
};

// For the simple GL_LINES shader
struct SimpleLineAttributes : public ShaderAttributes {
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float width = 1.0f; // Note: GL_LINES width is set via glLineWidth, not a uniform
};