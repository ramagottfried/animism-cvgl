#pragma once

#include "gl/Shader.hpp"
#include "gl/Transform2D.hpp"
#include "gl/FillMesh.hpp"
#include <glad/glad.h>
#include <glm/glm.hpp>
#include <optional>
#include <vector>
#include <string>
#include <memory>

#include "params/IControllable.hpp"

// What the shader specs need to know about the screen they draw into.
struct RenderContext
{
  float screenAspect = 1;  // the screen's width / height
  int screenHeight = 0;    // the screen's height in pixels
  float pictureAspect = 1; // the camera picture's aspect as placed in the screen
  // The analysed source's camera 0-1 -> screen 0-1 map, nullopt when unplaced, and the area it is
  // drawn in: the screen pixels, GL's bottom-left origin. What a camera-space drawable is drawn with.
  std::optional<Transform2D> cameraToScreen;
  glm::ivec4 cameraScissor{0};
};

struct common_uniform
{
  inline static constexpr const char *TransformMatrix = "transform_matrix";
};

/** One shader program: its name, source files, attribute block and uniforms. */
class ShaderSpec {
public:
    // Nested base class for shader-specific uniform data. Parameter setters write the fields on
    // any thread and the GL thread reads them, with no lock, on purpose: a float, int or bool
    // does not tear, and a vec can mix old and new components for one frame.
    struct Attributes {
        virtual ~Attributes() = default;
        // A drawable's default color. A shader with no color leaves this as a no-op.
        virtual void setColor(const glm::vec4& /*color*/) {}
    };

    virtual ~ShaderSpec() = default;

    virtual const char* getName() const = 0;
    // Source files, as paths relative to a shader folder (e.g. "engine/basic_vertex.vs").
    virtual std::string vertexFile() const = 0;
    virtual std::string fragmentFile() const = 0;
    virtual std::unique_ptr<Attributes> createAttributes() const = 0;
    // The mesh type this shader's vertex layout expects, and the primitive it is drawn with.
    virtual std::unique_ptr<Mesh> createMesh() const { return std::make_unique<FillMesh>(); }
    virtual GLenum drawMode() const { return GL_TRIANGLES; }
    // The parameters controlling one drawable's attribute block. Addresses are leaf names (no
    // leading slash); the scene prefixes them per drawable.
    virtual std::vector<Parameter> bindParameters(Attributes &attributes) const { return {}; }
    virtual void setupUniforms(Shader* shader, Attributes* attributes, const RenderContext& context) const = 0;
};