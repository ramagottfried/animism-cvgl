#pragma once

#include "cvglObjectBase.h"
#include "cvglTexture.hpp"
#include "ShaderSpec.hpp"
#include <glm/glm.hpp>
#include <string>
#include <memory>

// Defines the rendering style for standard objects (lines vs. filled polygons)
enum class DrawingStyle {
    FILLED,
    LINE
};

// A struct holding all state for a single renderable entity.
struct Drawable {
    std::string name;
    std::unique_ptr<cvglObjectBase> mesh;
    std::unique_ptr<cvglTexture> texture;
    std::unique_ptr<ShaderSpec::Attributes> attributes; // The new data contract
    bool enabled = false;
    GLenum draw_mode = GL_TRIANGLES;
    DrawingStyle style;
    bool is_static = false;
    int draw_order = 0;
    std::string shader_name;
    std::string osc_prefix; // OSC address prefix for this drawable's parameters, without slashes at the ends

    Drawable() : mesh(nullptr), texture(std::make_unique<cvglTexture>()) {}
};