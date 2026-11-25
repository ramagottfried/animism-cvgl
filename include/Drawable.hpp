#pragma once

#include "cvglObjectBase.h"
#include "cvglTexture.hpp"
#include "ShaderSpec.hpp"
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
    std::unique_ptr<cvglObjectBase> mesh;
    std::unique_ptr<cvglTexture> texture;
    std::unique_ptr<ShaderSpec::Attributes> attributes; // The new data contract
    bool enabled = false;
    GLenum draw_mode = GL_TRIANGLES;
    bool is_static = false;
    int draw_order = 0;
    std::string shader_name;
    std::string osc_prefix; // OSC address prefix for this drawable's parameters, without slashes at the ends
    // Where it is drawn while the loop is active: 0 the screen, 1 the loop's layer, 2 both (into
    // the loop and on the screen under it, where the loop is transparent).
    int feedback = 0;
    GLuint external_texture = 0; // when non-zero, bound instead of `texture` (an FBO's, which
                                 // ping-pongs; a cvimage layer's CV tex)

    Drawable() : mesh(nullptr), texture(std::make_unique<cvglTexture>()) {}
};

// What cvglScene::registerDrawable needs to know. The shader decides the mesh type, the draw
// mode and which parameters the drawable has.
struct DrawableConfig {
    std::string name;
    std::string shader;             // a ShaderSpec name
    std::optional<glm::vec4> color; // unset: the shader's own default
    bool enabled = false;
    bool is_static = false;         // geometry uploaded once instead of every frame
    int draw_order = 0;             // higher draws later, on top
    std::string osc_prefix;         // address prefix of its parameters; empty means its name
};