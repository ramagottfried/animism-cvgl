#pragma once

#include "gl/Mesh.hpp"
#include "gl/Texture.hpp"
#include "gl/ShaderSpec.hpp"
#include <glm/glm.hpp>
#include <string>
#include <memory>
#include <optional>

// Defines the rendering style for standard objects (lines vs. filled polygons)
enum class DrawingStyle {
    FILLED,
    LINE
};

// A struct holding all state for a single renderable entity.
struct Drawable {
    std::string name;
    std::unique_ptr<Mesh> mesh;
    std::unique_ptr<Texture> texture;
    std::unique_ptr<ShaderSpec::Attributes> attributes;
    bool enabled = false; // set on any thread by /enable; plain, like ShaderSpec::Attributes
    GLenum draw_mode = GL_TRIANGLES;
    bool is_static = false; // not rebuilt from analysis: kept until its owner replaces it
    int draw_order = 0; // set on any thread by /order; Scene::sortDrawables reads it once
    bool camera_space = false; // drawn through the analysed camera's placement; else screen space
    std::string shader_name;
    std::string osc_prefix; // OSC address prefix for this drawable's parameters, without slashes at the ends
    GLuint external_texture = 0; // when non-zero, bound instead of `texture` (an FBO's, which
                                 // ping-pongs; a fill's tex)

    Drawable() : mesh(nullptr), texture(std::make_unique<Texture>()) {}
};

// What Scene::registerDrawable needs to know. The shader decides the mesh type, the draw
// mode and which parameters the drawable has.
struct DrawableConfig {
    std::string name;
    std::string shader;             // a ShaderSpec name
    std::optional<glm::vec4> color; // unset: the shader's own default
    bool enabled = false;
    bool is_static = false;         // not rebuilt from analysis: kept until its owner replaces it
    int draw_order = 0;             // higher draws later, on top
    std::string osc_prefix;         // address prefix of its parameters; empty means its name
    bool camera_space = false;      // built from the analysis or showing `camera`: drawn through
                                    // the analysed camera's placement; else in screen space
};