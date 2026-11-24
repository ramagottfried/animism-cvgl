#pragma once

#include "EmbeddedShaders.h"
#include "ParameterHelpers.hpp"
#include "ShaderSpec.hpp"
#include "cvglConversions.hpp"
#include "cvglLineObject.h"
#include <cmath>
#include <glm/glm.hpp>

/**
 * @file StandardShaderSpecs.hpp
 * @brief Contains concrete implementations of ShaderSpec.
 *
 * Each class here is a self-contained blueprint for a single shader program,
 * defining its name, its uniform names, its source files, and the structure
 * of the uniform data it requires.
 */

// A namespace for uniforms that are common to all shader programs
struct common_uniform
{
  inline static constexpr const char *TransformMatrix = "transform_matrix";
};

// --- Definition for the "solid" shader ---
class SolidShaderSpec : public ShaderSpec
{
public:
  // Defines all the canonical names associated with this shader.
  struct tag
  {
    inline static constexpr const char *Name = "solid";
    struct uniform
    {
      inline static constexpr const char *Color = "solid_color";
    };
  };

  // Defines the data contract for this specific shader.
  struct Attributes : public ShaderSpec::Attributes
  {
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    void setColor(const glm::vec4 &c) override
    {
      color = c;
    }
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("solid_color.fs"), true);
  }

  std::unique_ptr<ShaderSpec::Attributes> createAttributes() const override
  {
    return std::make_unique<Attributes>();
  }

  void setupUniforms(cvglShader *shader, ShaderSpec::Attributes *attributes,
                     const RenderContext &context) const override
  {
    if (auto *attrs = static_cast<Attributes *>(attributes))
    {
      shader->setVec4(tag::uniform::Color, attrs->color);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {param::Color("color", "Set solid color (RGBA).", a.color)};
  }
};

// --- Definition for the "screen" shader ---
class ScreenShaderSpec : public ShaderSpec
{
public:
  // Defines all the canonical names associated with this shader.
  struct tag
  {
    inline static constexpr const char *Name = "screen";
    struct uniform
    {
      inline static constexpr const char *Contrast = "contrast";
      inline static constexpr const char *Brightness = "brightness";
      inline static constexpr const char *Saturation = "saturation";
      inline static constexpr const char *Gamma = "gamma";
      inline static constexpr const char *VignetteXYR = "vignette_xyr_aspect";
      inline static constexpr const char *VignetteFade = "vignette_fadeSize";
      inline static constexpr const char *DrawRangeY = "drawRange_y";
      inline static constexpr const char *DrawRangeX = "drawRange_x";
      inline static constexpr const char *DrawRangeFeather = "drawRange_feather";
      inline static constexpr const char *Texture = "framebuffer_tex";
    };
  };

  // Defines the data contract for this specific shader.
  struct Attributes : public ShaderSpec::Attributes
  {
    float contrast = 1.f;
    float brightness = 0.f;
    float saturation = 1.f;
    float gamma = 1.f;
    glm::vec4 vignette_xyr_aspect{0.5f, 0.5f, 1.0f, 0.0f};
    float vignette_fadeSize = 0.5f;
    glm::vec2 drawRange_y{0.0f, 1.0f};
    glm::vec2 drawRange_x{0.0f, 1.0f};
    float drawRange_feather = 0.0f;
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("crop_fragment.fs"), true);
  }

  std::unique_ptr<ShaderSpec::Attributes> createAttributes() const override
  {
    return std::make_unique<Attributes>();
  }

  void setupUniforms(cvglShader *shader, ShaderSpec::Attributes *attributes,
                     const RenderContext &context) const override
  {
    if (auto *attrs = static_cast<Attributes *>(attributes))
    {
      shader->setFloat(tag::uniform::Contrast, attrs->contrast);
      shader->setFloat(tag::uniform::Brightness, attrs->brightness);
      shader->setFloat(tag::uniform::Saturation, attrs->saturation);
      shader->setFloat(tag::uniform::Gamma, attrs->gamma);

      glm::vec4 vignette_params = attrs->vignette_xyr_aspect;
      // Inject aspect ratio only if user hasn't set it (default 1.0 or 0.0)
      if (vignette_params.w <= 1.0f) {
           vignette_params.w = context.aspectRatio; 
      }
      shader->setVec4(tag::uniform::VignetteXYR, vignette_params);

      shader->setFloat(tag::uniform::VignetteFade, attrs->vignette_fadeSize);
      shader->setVec2(tag::uniform::DrawRangeY, attrs->drawRange_y);
      shader->setVec2(tag::uniform::DrawRangeX, attrs->drawRange_x);
      shader->setFloat(tag::uniform::DrawRangeFeather, attrs->drawRange_feather);
      shader->setInt(tag::uniform::Texture, 0);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);

    // Edge mask: (left, right) and (top, bottom) cut positions in 0-1 image coordinates.
    auto drawRange = [&a](const char *address, const char *description,
                          glm::vec2 Attributes::*member)
    {
      return param::FloatArray(
          address, description,
          [&a, member]() -> std::vector<float> { return {(a.*member).x, (a.*member).y}; },
          [&a, member](const OSCAtomVector &v)
          {
            if (v.size() >= 2)
              a.*member = {v.template get<float>(0), v.template get<float>(1)};
          },
          0.0f, 1.0f);
    };

    return {
        param::Float("brightness", "Adjusts screen brightness.", a.brightness, -1.0f, 1.0f),
        param::Float("contrast", "Adjusts screen contrast.", a.contrast, 0.0f, 2.0f),
        param::Float("saturation", "Adjusts screen saturation.", a.saturation, 0.0f, 2.0f),
        param::Float("gamma", "Adjusts screen gamma.", a.gamma, 0.0f, 3.0f),
        param::FloatArray(
            "vignette/xyr", "Set vignette position and radius.",
            [&a]() -> std::vector<float>
            {
              return {a.vignette_xyr_aspect.x, a.vignette_xyr_aspect.y, a.vignette_xyr_aspect.z};
            },
            [&a](const OSCAtomVector &v)
            {
              if (v.size() >= 3)
              {
                a.vignette_xyr_aspect = {v.template get<float>(0), v.template get<float>(1),
                                         v.template get<float>(2), 0.0f};
              }
            }),
        param::Float("vignette/fadeSize", "Set vignette fade size.", a.vignette_fadeSize, 0.0f,
                     2.0f),
        drawRange("drawRange/x", "Visible range left, right (0-1).", &Attributes::drawRange_x),
        drawRange("drawRange/y", "Visible range top, bottom (0-1).", &Attributes::drawRange_y),
        param::Float("drawRange/feather", "Soft edge width inward from each cut (0 = hard).",
                     a.drawRange_feather, 0.0f, 0.5f),
    };
  }
};

// --- Definition for the "line_extrude" shader ---
class LineExtrudeShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "line_extrude";
    struct uniform
    {
      inline static constexpr const char *Color = "solid_color"; // This shader uses the same uniform name
      inline static constexpr const char *LineWidth = "line_width";
      inline static constexpr const char *AspectRatio = "aspect_ratio";
    };
  };

  // This shader needs its own attributes to handle line width.
  struct Attributes : public ShaderSpec::Attributes
  {
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    void setColor(const glm::vec4 &c) override
    {
      color = c;
    }
    float width = 1.0f;
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("line_extrude.vs"),
                                        EMBEDDED_SHADERS.at("solid_color.fs"), true);
  }

  std::unique_ptr<ShaderSpec::Attributes> createAttributes() const override
  {
    return std::make_unique<Attributes>();
  }

  // Lines are extruded into a strip in the vertex shader, from cvglLineObject's layout.
  std::unique_ptr<cvglObjectBase> createMesh() const override
  {
    return std::make_unique<cvglLineObject>();
  }

  GLenum drawMode() const override
  {
    return GL_TRIANGLE_STRIP;
  }

  void setupUniforms(cvglShader *shader, ShaderSpec::Attributes *attributes,
                     const RenderContext &context) const override
  {
    if (auto *attrs = static_cast<Attributes *>(attributes))
    {
      // --- DEBUGGING: Print the values being sent to the line shader ---
      // std::cout << "LineExtrude: width=" << attrs->width << " color=(" << attrs->color.r << ","
      // << attrs->color.g << "," << attrs->color.b << ")" << std::endl;

      shader->setVec4(tag::uniform::Color, attrs->color);

      float normalized_thickness = attrs->width / ((float)context.windowHeight / 2.0f);
      shader->setFloat(tag::uniform::LineWidth, normalized_thickness);
      shader->setFloat(tag::uniform::AspectRatio, context.aspectRatio);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Color("color", "Set line color (RGBA).", a.color),
        param::Float("width", "Set line width.", a.width, 0.5f, 50.0f),
    };
  }
};

// --- Definition for the "mask_overlay" shader ---
class MaskOverlayShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "mask_overlay";
    struct uniform
    {
      inline static constexpr const char *MaskColor = "mask_color";
      inline static constexpr const char *MaskTex = "mask_tex";
      inline static constexpr const char *MaskInvert = "mask_invert";
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    void setColor(const glm::vec4 &c) override
    {
      color = c;
    }
    float invert{0.0f}; // 0.0 = normal, 1.0 = inverted
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("mask_overlay.fs"), true);
  }

  std::unique_ptr<ShaderSpec::Attributes> createAttributes() const override
  {
    return std::make_unique<Attributes>();
  }

  void setupUniforms(cvglShader *shader, ShaderSpec::Attributes *attributes,
                     const RenderContext &context) const override
  {
    if (auto *attrs = static_cast<Attributes *>(attributes))
    {
      shader->setVec4(tag::uniform::MaskColor, attrs->color);
      shader->setInt(tag::uniform::MaskTex, 0);
      shader->setFloat(tag::uniform::MaskInvert, attrs->invert);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Color("color", "Set mask overlay color (RGBA).", a.color),
        param::Bool("invert", "Invert the mask display (0=normal, 1=inverted).", a.invert),
    };
  }
};

// --- Definition for the "feedback" shader (the loop's accumulate pass) ---
// Drawn by the scene itself, not as a drawable. Its attribute block is owned by the scene and its
// parameters live under /feedback/.
class FeedbackShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "feedback";
    struct uniform
    {
      inline static constexpr const char *Layer = "layer_tex";
      inline static constexpr const char *Previous = "prev_tex";
      inline static constexpr const char *Keep = "keep";
      inline static constexpr const char *In = "feed_in";
      inline static constexpr const char *Field = "field_tex";
      inline static constexpr const char *Step = "step_amt";
      inline static constexpr const char *ScreenToCam = "screen_to_cam";
      inline static constexpr const char *VelToScreen = "vel_to_screen";
      inline static constexpr const char *KeyTarget = "key_target";
      inline static constexpr const char *KeyTol = "key_tol";
      inline static constexpr const char *KeyFade = "key_fade";
      inline static constexpr const char *KeyMix = "key_mix";
      inline static constexpr const char *KeyErase = "key_erase";
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    // OSC parameters
    float decay = 1.0f;  // seconds for the trails to fall 60 dB
    float scalar = 0.0f; // per-frame multiplier; overrides decay when > 0
    float in = 1.0f;     // how much of the new content enters the loop
    float amt = 0.0f;    // displacement along the flow field; 1 = at the field's own speed
    // Luma key on the feed-in: new content near key_target luma does not enter the loop.
    float key_target = 0.0f;
    float key_tol = 0.1f;
    float key_fade = 0.1f;
    float key_mix = 0.0f; // 0 = no key
    float key_erase = 0.0f; // 1 = keyed pixels clear the loop instead of keeping its history
    // Written by the scene each active frame from the above, not parameters.
    float k = 1.0f;
    float step = 0.0f; // amt * dt, or 0 when there is no fresh field
    glm::mat3 screen_to_cam = glm::mat3(1.0f);
    glm::mat2 vel_to_screen = glm::mat2(1.0f);
  };

  // The per-frame multiplier on the previous buffer.
  static float computeK(float decay, float scalar, float dt)
  {
    if (scalar > 0.0f)
      return scalar;
    if (decay <= 0.0f)
      return 0.0f;
    if (dt <= 0.0f)
      return 1.0f;
    return std::pow(0.001f, dt / decay);
  }

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("feedback.fs"), true);
  }

  std::unique_ptr<ShaderSpec::Attributes> createAttributes() const override
  {
    return std::make_unique<Attributes>();
  }

  void setupUniforms(cvglShader *shader, ShaderSpec::Attributes *attributes,
                     const RenderContext & /*context*/) const override
  {
    if (auto *attrs = static_cast<Attributes *>(attributes))
    {
      // The quad fills the target, which already carries the aspect transform.
      shader->setMat4(common_uniform::TransformMatrix, glm::mat4(1.0f));
      shader->setInt(tag::uniform::Layer, 0);
      shader->setInt(tag::uniform::Previous, 1);
      shader->setFloat(tag::uniform::Keep, attrs->k);
      shader->setFloat(tag::uniform::In, attrs->in);
      shader->setInt(tag::uniform::Field, 2);
      shader->setFloat(tag::uniform::Step, attrs->step);
      shader->setMat3(tag::uniform::ScreenToCam, attrs->screen_to_cam);
      shader->setMat2(tag::uniform::VelToScreen, attrs->vel_to_screen);
      shader->setFloat(tag::uniform::KeyTarget, attrs->key_target);
      shader->setFloat(tag::uniform::KeyTol, attrs->key_tol);
      shader->setFloat(tag::uniform::KeyFade, attrs->key_fade);
      shader->setFloat(tag::uniform::KeyMix, attrs->key_mix);
      shader->setFloat(tag::uniform::KeyErase, attrs->key_erase);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Float("decay", "Seconds for the trails to fall to -60 dB (0 = no trails).", a.decay,
                     0.0f, 60.0f),
        param::Float("scalar", "Per-frame multiplier on the trails; above 0 it overrides decay.",
                     a.scalar, 0.0f, 1.0f),
        param::Float("in", "How much of the new content enters the loop.", a.in, 0.0f, 1.0f),
        param::Float("displace/amt",
                     "Displace the trails along the camera flow field (0 = off, also stops flow).",
                     a.amt, -2.0f, 2.0f),
        param::Float("key/target", "Luma the key removes from the feed-in.", a.key_target, 0.0f,
                     1.0f),
        param::Float("key/tol", "Luma distance from target that is fully keyed out.", a.key_tol,
                     0.0f, 1.0f),
        param::Float("key/fade", "Luma range over which the key fades back in.", a.key_fade, 0.0f,
                     1.0f),
        param::Float("key/mix", "Amount of luma key on the feed-in (0 = off).", a.key_mix, 0.0f,
                     1.0f),
        param::Float("key/erase",
                     "Keyed pixels clear the loop (1) instead of keeping its history (0).",
                     a.key_erase, 0.0f, 1.0f),
    };
  }
};

// --- Definition for the "flow" shader (GPU flow between two camera frames) ---
// Drawn by the scene itself into the field target. Its parameters live under /flow/.
class FlowShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "flow";
    struct uniform
    {
      inline static constexpr const char *Previous = "prev_tex";
      inline static constexpr const char *Current = "cur_tex";
      inline static constexpr const char *Radius = "radius";
      inline static constexpr const char *Lambda = "lambda";
      inline static constexpr const char *Method = "method";
      inline static constexpr const char *Interval = "interval";
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    // OSC parameters
    int method = 0;       // 0 hsflow, 1 normal flow, 2 DIS (CPU)
    float radius = 0.01f; // gradient offset, fraction of the frame height
    float lambda = 0.5f;  // regularizer, in contrast^2
    int height = 270;     // rows the frame is area-resized to (capped at the frame's own)
    // Written by the scene for each pair, not a parameter.
    float interval = 1.0f; // seconds between the two frames
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("flow.fs"), true);
  }

  std::unique_ptr<ShaderSpec::Attributes> createAttributes() const override
  {
    return std::make_unique<Attributes>();
  }

  void setupUniforms(cvglShader *shader, ShaderSpec::Attributes *attributes,
                     const RenderContext & /*context*/) const override
  {
    if (auto *attrs = static_cast<Attributes *>(attributes))
    {
      shader->setMat4(common_uniform::TransformMatrix, glm::mat4(1.0f));
      shader->setInt(tag::uniform::Previous, 0);
      shader->setInt(tag::uniform::Current, 1);
      shader->setFloat(tag::uniform::Radius, attrs->radius);
      shader->setFloat(tag::uniform::Lambda, attrs->lambda);
      shader->setInt(tag::uniform::Method, attrs->method);
      shader->setFloat(tag::uniform::Interval, attrs->interval);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Int("method", "Flow method: 0 = hsflow, 1 = normal flow, 2 = DIS (CPU).",
                   a.method, 0, 2),
        param::Float("radius", "Gradient offset, as a fraction of the frame height.", a.radius,
                     0.001f, 0.1f),
        param::Float("lambda", "Regularizer, in contrast squared; damps edges below its root.",
                     a.lambda, 0.0f, 2.0f),
        param::Int("height", "Rows the camera frame is resized to for flow (never upscaled).",
                   a.height, 32, 2160),
    };
  }
};

// --- Definition for the "composite" shader (the loop buffer on screen) ---
class CompositeShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "composite";
    struct uniform
    {
      inline static constexpr const char *Texture = "framebuffer_tex";
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("composite.fs"), true);
  }

  std::unique_ptr<ShaderSpec::Attributes> createAttributes() const override
  {
    return std::make_unique<Attributes>();
  }

  void setupUniforms(cvglShader *shader, ShaderSpec::Attributes * /*attributes*/,
                     const RenderContext & /*context*/) const override
  {
    // What was drawn into the loop already has the aspect transform; do not apply it twice.
    shader->setMat4(common_uniform::TransformMatrix, glm::mat4(1.0f));
    shader->setInt(tag::uniform::Texture, 0);
  }
};
