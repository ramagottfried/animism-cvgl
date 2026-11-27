#pragma once

#include "cvglShader.hpp"
 // Forward declare to avoid circular dependency
#include "cvglContext.hpp" // For RenderContext
#include "cvglStandardObject.h"
#include <glm/glm.hpp>
#include <string>
#include <memory>

#include "IControllable.hpp"

/**
 * @class ShaderSpec
 * @brief A complete blueprint for a shader program.
 *
 * This abstract class defines the interface for a shader blueprint. Each concrete
 * implementation will provide the specific details for one shader program,
 * such as its name, its source files, and the data attributes it requires.
 */
class ShaderSpec {
public:
    // Nested base class for shader-specific uniform data.
    struct Attributes {
        virtual ~Attributes() = default;
        // A drawable's default color. A shader with no color leaves this as a no-op.
        virtual void setColor(const glm::vec4& /*color*/) {}
    };

    virtual ~ShaderSpec() = default;

    // Gets the canonical name of the shader program.
    virtual const char* getName() const = 0;
    // Source files, as paths relative to a shader folder (e.g. "engine/basic_vertex.vs").
    virtual std::string vertexFile() const = 0;
    virtual std::string fragmentFile() const = 0;
    // Factory method to create the corresponding Attributes data block.
    virtual std::unique_ptr<Attributes> createAttributes() const = 0;
    // The mesh type this shader's vertex layout expects, and the primitive it is drawn with.
    virtual std::unique_ptr<cvglObjectBase> createMesh() const { return std::make_unique<cvglStandardObject>(); }
    virtual GLenum drawMode() const { return GL_TRIANGLES; }
    // The parameters controlling one drawable's attribute block. Addresses are leaf names (no
    // leading slash); the scene prefixes them per drawable.
    virtual std::vector<Parameter> bindParameters(Attributes &attributes) const { return {}; }
    // Sets the specific uniforms for this shader.
    virtual void setupUniforms(cvglShader* shader, Attributes* attributes, const RenderContext& context) const = 0;
};