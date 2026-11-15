#pragma once

#include "cvglShader.hpp"
 // Forward declare to avoid circular dependency
#include "cvglContext.hpp" // For RenderContext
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
    };

    virtual ~ShaderSpec() = default;

    // Gets the canonical name of the shader program.
    virtual const char* getName() const = 0;
    // Factory method to create an instance of the cvglShader from source files.
    virtual std::unique_ptr<cvglShader> createShader(const std::string& base_path) const = 0;
    // Factory method to create the corresponding Attributes data block.
    virtual std::unique_ptr<Attributes> createAttributes() const = 0;
    // The parameters controlling one drawable's attribute block. Addresses are leaf names (no
    // leading slash); the scene prefixes them per drawable.
    virtual std::vector<Parameter> bindParameters(Attributes &attributes) const { return {}; }
    // Sets the specific uniforms for this shader.
    virtual void setupUniforms(cvglShader* shader, Attributes* attributes, const RenderContext& context) const = 0;
};