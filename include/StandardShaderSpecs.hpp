#pragma once

#include "EmbeddedShaders.h"
#include "ParameterHelpers.hpp"
#include "ShaderSpec.hpp"
#include "cvglConversions.hpp"
#include "cvglLineObject.h"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <iostream>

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

// --- Definition for the "fill" shader ---
// The layers, the contour and the filled hull: a solid colour, or a named tex placed by its space.
class FillShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "fill";
    struct uniform
    {
      inline static constexpr const char *Color = "fill_color";
      inline static constexpr const char *Tex = "fill_tex";
      inline static constexpr const char *Invert = "fill_invert";
      inline static constexpr const char *Channels = "fill_channels";
      inline static constexpr const char *Space = "fill_space";
      inline static constexpr const char *Premultiplied = "fill_premultiplied";
      inline static constexpr const char *ScreenSize = "fill_screen_size";
      inline static constexpr const char *MaskTex = "mask_tex";
      inline static constexpr const char *MaskChannels = "mask_channels";
      inline static constexpr const char *MaskSpace = "mask_space";
      inline static constexpr const char *MaskInvert = "mask_invert";
      inline static constexpr const char *ScreenToCam = "screen_to_cam";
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
    // Set by the scene, per pass: of the tex bound. -1 the solid colour, 0 nothing (draws
    // nothing), 1 mono, 2 mask (R value, G coverage), 3 colour.
    int channels{0};
    int space{0}; // 0 camera (the mesh's texcoords), 1 screen; set by the scene
    bool premultiplied{false};         // the colour tex holds premultiplied alpha; set by the scene
    glm::vec2 screen_size{1.0f, 1.0f}; // the bound framebuffer's size; set by the scene
    bool full_window{
        false}; // draw with an identity transform, covering the window; set by the scene
    // The layer mask, set by the scene per pass: -1 no mask (a fill always), 0 no data, 1 mono,
    // 2 mask, 3 colour; mask_texture is on unit 1 (0: nothing to read).
    int mask_channels{-1};
    int mask_space{0};
    GLuint mask_texture{0};
    float mask_invert{0.0f}; // the mask as 1 - m (the parameter, layers only)
    glm::mat3 screen_to_cam{1.0f};
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("fill.fs"), true);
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
      shader->setInt(tag::uniform::Tex, 0);
      shader->setFloat(tag::uniform::Invert, attrs->invert);
      shader->setInt(tag::uniform::Channels, attrs->channels);
      shader->setInt(tag::uniform::Space, attrs->space);
      shader->setInt(tag::uniform::Premultiplied, attrs->premultiplied ? 1 : 0);
      shader->setVec2(tag::uniform::ScreenSize, attrs->screen_size);
      shader->setInt(tag::uniform::MaskTex, 1);
      shader->setInt(tag::uniform::MaskChannels, attrs->mask_channels);
      shader->setInt(tag::uniform::MaskSpace, attrs->mask_space);
      shader->setFloat(tag::uniform::MaskInvert, attrs->mask_invert);
      shader->setMat3(tag::uniform::ScreenToCam, attrs->screen_to_cam);
      // The renderer set the transform before this; a screen-space tex covers the window instead.
      if (attrs->full_window)
        shader->setMat4(common_uniform::TransformMatrix, glm::mat4(1.0f));
      // Every sampler needs a complete texture, so a mask with nothing to read gets a stand-in.
      glActiveTexture(GL_TEXTURE1);
      glBindTexture(GL_TEXTURE_2D, attrs->mask_texture);
      glActiveTexture(GL_TEXTURE0);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Color("color",
                     "Set the colour (RGBA): the fill of a mono tex or a mask, and with no tex; a "
                     "colour tex takes only its alpha.",
                     a.color),
        param::Bool("invert", "Invert a mono tex or a mask (0=normal, 1=inverted).", a.invert),
    };
  }
};

// --- Definition for the "feedback" shader (the loop's accumulate pass) ---
// Drawn by the scene itself, not as a drawable. Its attribute block is owned by the scene and its
// parameters live under /feedback/. The two mask names (/feedback/pregain/mask, /feedback/fb/mask)
// are the scene's own parameters.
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
      inline static constexpr const char *Fb = "fb";
      inline static constexpr const char *Pregain = "pregain";
      inline static constexpr const char *Field = "field_tex";
      inline static constexpr const char *Step = "step_amt";
      inline static constexpr const char *ScreenToCam = "screen_to_cam";
      inline static constexpr const char *VelToScreen = "vel_to_screen";
      inline static constexpr const char *PregainMask = "pregain_mask";
      inline static constexpr const char *FbMask = "fb_mask";
      inline static constexpr const char *PregainInvert = "pregain_invert";
      inline static constexpr const char *FbInvert = "fb_invert";
      inline static constexpr const char *FbMaskExp = "fb_mask_exp";
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    // OSC parameters
    float decay = 1.0f;          // seconds for the trails to fall 60 dB
    float fb = 0.0f;             // per-frame multiplier; overrides decay when > 0
    float pregain = 1.0f;        // how much of the new content enters the loop
    float amt = 0.0f;            // displacement along the flow field; 1 = at the field's own speed
    float pregain_invert = 0.0f; // the pregain mask's value as 1 - value
    float fb_invert = 0.0f;      // the fb mask's value as 1 - value
    // Written by the scene each active frame from the above, not parameters.
    float k = 1.0f;
    float step = 0.0f;        // amt * dt, or 0 when there is no fresh field
    float fb_mask_exp = 0.0f; // 60 * dt, or 0 when no time has passed
    glm::mat3 screen_to_cam = glm::mat3(1.0f);
    glm::mat2 vel_to_screen = glm::mat2(1.0f);
  };

  // The per-frame multiplier on the previous buffer.
  static float computeK(float decay, float fb, float dt)
  {
    if (fb > 0.0f)
      return fb;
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
      shader->setFloat(tag::uniform::Fb, attrs->k);
      shader->setFloat(tag::uniform::Pregain, attrs->pregain);
      shader->setInt(tag::uniform::Field, 2);
      shader->setFloat(tag::uniform::Step, attrs->step);
      shader->setMat3(tag::uniform::ScreenToCam, attrs->screen_to_cam);
      shader->setMat2(tag::uniform::VelToScreen, attrs->vel_to_screen);
      shader->setInt(tag::uniform::PregainMask, 3);
      shader->setInt(tag::uniform::FbMask, 4);
      shader->setFloat(tag::uniform::PregainInvert, attrs->pregain_invert);
      shader->setFloat(tag::uniform::FbInvert, attrs->fb_invert);
      shader->setFloat(tag::uniform::FbMaskExp, attrs->fb_mask_exp);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Float("decay", "Seconds for the trails to fall to -60 dB (0 = no trails).", a.decay,
                     0.0f, 60.0f),
        param::Float("fb", "Per-frame multiplier on the trails; above 0 it overrides decay.", a.fb,
                     0.0f, 1.0f),
        param::Float("pregain", "How much of the new content enters the loop.", a.pregain, 0.0f,
                     1.0f),
        param::Float("displace/amt",
                     "Displace the trails along the camera flow field (0 = off; flow also runs "
                     "while a mask named motion is in use).",
                     a.amt, -2.0f, 2.0f),
        param::Bool("pregain/invert", "The pregain mask's value as 1 - value (0 = off).",
                    a.pregain_invert),
        param::Bool("fb/invert", "The fb mask's value as 1 - value (0 = off).", a.fb_invert),
    };
  }
};

// --- Definition for the "lumakey" shader (mask producer: keys a tex on luma) ---
// Drawn by the scene itself into the mask target. Its parameters live under /lumakey/; the tex
// it keys (/lumakey/in) is the scene's.
class LumakeyShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "lumakey";
    struct uniform
    {
      inline static constexpr const char *In = "in_tex";
      inline static constexpr const char *InChannels = "in_channels";
      inline static constexpr const char *InSpace = "in_space";
      inline static constexpr const char *InPremultiplied = "in_premultiplied";
      inline static constexpr const char *ScreenToCam = "screen_to_cam";
      inline static constexpr const char *Luma = "luma";
      inline static constexpr const char *Tol = "tol";
      inline static constexpr const char *Fade = "fade";
      inline static constexpr const char *Amount = "amount"; // /lumakey/mix; mix is a GLSL builtin
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    float luma = 0.0f; // the luma keyed out
    float tol = 0.1f;  // luma distance from luma that is fully keyed (value 0)
    float fade = 0.1f; // luma range over which the value rises to 1; 0 = a hard edge
    float mix = 1.0f;  // 0 = value 1 everywhere
    // Written by the scene each pass, not parameters: the input tex as resolved.
    int in_channels = 3;      // 1 mono, 2 mask, 3 colour
    int in_space = 1;         // 0 camera, 1 screen
    int in_premultiplied = 0; // colour only
    glm::mat3 screen_to_cam = glm::mat3(1.0f);
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("lumakey.fs"), true);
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
      shader->setInt(tag::uniform::In, 0);
      shader->setInt(tag::uniform::InChannels, attrs->in_channels);
      shader->setInt(tag::uniform::InSpace, attrs->in_space);
      shader->setInt(tag::uniform::InPremultiplied, attrs->in_premultiplied);
      shader->setMat3(tag::uniform::ScreenToCam, attrs->screen_to_cam);
      shader->setFloat(tag::uniform::Luma, attrs->luma);
      shader->setFloat(tag::uniform::Tol, attrs->tol);
      shader->setFloat(tag::uniform::Fade, attrs->fade);
      shader->setFloat(tag::uniform::Amount, attrs->mix);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Float("luma", "The luma keyed out.", a.luma, 0.0f, 1.0f),
        param::Float("tol", "Luma distance from luma that is fully keyed (value 0).", a.tol, 0.0f,
                     1.0f),
        param::Float("fade", "Luma range over which the value rises to 1 (0 = a hard edge).",
                     a.fade, 0.0f, 1.0f),
        param::Float("mix", "Amount of key (0 = value 1 everywhere).", a.mix, 0.0f, 1.0f),
    };
  }
};

// --- Definition for the "mix" shader (an operation in /chain: GLSL mix(a, b, w) of two texes) ---
// Drawn by the scene itself into the mix target. Its parameters live under /mix/; the texes it
// reads (/mix/a, /mix/b, /mix/amount/mask) are the scene's.
class MixShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "mix";
    struct uniform
    {
      inline static constexpr const char *A = "a_tex";
      inline static constexpr const char *B = "b_tex";
      inline static constexpr const char *Mask = "mask_tex";
      inline static constexpr const char *AChannels = "a_channels";
      inline static constexpr const char *BChannels = "b_channels";
      inline static constexpr const char *MaskChannels = "mask_channels";
      inline static constexpr const char *ASpace = "a_space";
      inline static constexpr const char *BSpace = "b_space";
      inline static constexpr const char *MaskSpace = "mask_space";
      inline static constexpr const char *APremultiplied = "a_premultiplied";
      inline static constexpr const char *BPremultiplied = "b_premultiplied";
      inline static constexpr const char *ScreenToCam = "screen_to_cam";
      inline static constexpr const char *Amount = "amount";
      inline static constexpr const char *MaskInvert = "mask_invert";
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    float amount = 0.0f;      // the weight toward b, times the mask
    float mask_invert = 0.0f; // the mask as 1 - m
    // Written by the scene each pass, not parameters: the inputs as resolved.
    int a_channels = 0, b_channels = 0;           // 0 no data, 1 mono, 2 mask, 3 colour
    int mask_channels = -1;                       // -1 no mask, else as above
    int a_space = 1, b_space = 1, mask_space = 1; // 0 camera, 1 screen
    int a_premultiplied = 0, b_premultiplied = 0; // colour only
    glm::mat3 screen_to_cam = glm::mat3(1.0f);
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("mix.fs"), true);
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
      shader->setInt(tag::uniform::A, 0);
      shader->setInt(tag::uniform::B, 1);
      shader->setInt(tag::uniform::Mask, 2);
      shader->setInt(tag::uniform::AChannels, attrs->a_channels);
      shader->setInt(tag::uniform::BChannels, attrs->b_channels);
      shader->setInt(tag::uniform::MaskChannels, attrs->mask_channels);
      shader->setInt(tag::uniform::ASpace, attrs->a_space);
      shader->setInt(tag::uniform::BSpace, attrs->b_space);
      shader->setInt(tag::uniform::MaskSpace, attrs->mask_space);
      shader->setInt(tag::uniform::APremultiplied, attrs->a_premultiplied);
      shader->setInt(tag::uniform::BPremultiplied, attrs->b_premultiplied);
      shader->setMat3(tag::uniform::ScreenToCam, attrs->screen_to_cam);
      shader->setFloat(tag::uniform::Amount, attrs->amount);
      shader->setFloat(tag::uniform::MaskInvert, attrs->mask_invert);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Float("amount", "The weight toward b: 0 = a, 1 = b, times the mask.", a.amount, 0.0f,
                     1.0f),
        param::Bool("amount/invert", "The mask as 1 - m.", a.mask_invert),
    };
  }
};

// --- Definition for the "cvmask" shader (mask producer: a CV tex mapped into screen space) ---
// Drawn by the scene itself into the mask target of each cv_<name> entry. No parameters.
class CvMaskShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "cvmask";
    struct uniform
    {
      inline static constexpr const char *Tex = "tex";
      inline static constexpr const char *ScreenToCam = "screen_to_cam";
      inline static constexpr const char *Channels = "channels";
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    // Written by the scene each pass, not parameters.
    glm::mat3 screen_to_cam = glm::mat3(1.0f);
    int channels = 1; // the tex's channel count: 1 or 3
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("cvmask.fs"), true);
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
      shader->setInt(tag::uniform::Tex, 0);
      shader->setMat3(tag::uniform::ScreenToCam, attrs->screen_to_cam);
      shader->setInt(tag::uniform::Channels, attrs->channels);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes & /*attributes*/) const override
  {
    return {};
  }
};

// --- Definition for the "motion" shader (mask producer: keys the flow field on speed) ---
// Drawn by the scene itself into the mask target. Its parameters live under /motion/.
class MotionShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "motion";
    struct uniform
    {
      inline static constexpr const char *Field = "field_tex";
      inline static constexpr const char *ScreenToCam = "screen_to_cam";
      inline static constexpr const char *Aspect = "aspect";
      inline static constexpr const char *Fresh = "fresh";
      inline static constexpr const char *Tol = "tol";
      inline static constexpr const char *Fade = "fade";
      inline static constexpr const char *Amount = "amount"; // /motion/mix; mix is a GLSL builtin
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    // OSC parameters
    float tol = 0.05f; // speed, in frame heights per second, below which the value is 0
    float fade = 0.1f; // speed range over which the value rises to 1; 0 = a hard edge
    float mix = 1.0f;  // 0 = value 1 everywhere
    // Written by the scene each pass, not parameters.
    glm::mat3 screen_to_cam = glm::mat3(1.0f);
    float aspect = 1.0f; // the field's width over its height
    float fresh = 0.0f;  // 1 when the field is current
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("motion.fs"), true);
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
      shader->setInt(tag::uniform::Field, 0);
      shader->setMat3(tag::uniform::ScreenToCam, attrs->screen_to_cam);
      shader->setFloat(tag::uniform::Aspect, attrs->aspect);
      shader->setFloat(tag::uniform::Fresh, attrs->fresh);
      shader->setFloat(tag::uniform::Tol, attrs->tol);
      shader->setFloat(tag::uniform::Fade, attrs->fade);
      shader->setFloat(tag::uniform::Amount, attrs->mix);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    return {
        param::Float("tol", "Speed, in frame heights per second, below which the value is 0.",
                     a.tol, 0.0f, 2.0f),
        param::Float("fade", "Speed range over which the value rises to 1 (0 = a hard edge).",
                     a.fade, 0.0f, 2.0f),
        param::Float("mix", "Amount of key (0 = value 1 everywhere).", a.mix, 0.0f, 1.0f),
    };
  }
};

// --- Definition for the "mask_combine" shader (mask producer: two masks in, one mask out) ---
// Drawn by the scene itself into the mask target, which binds the two inputs it resolved on
// units 0 and 1. Its parameters live under /mask_combine/; the input names (a, b) are the scene's.
class MaskCombineShaderSpec : public ShaderSpec
{
public:
  struct tag
  {
    inline static constexpr const char *Name = "mask_combine";
    struct uniform
    {
      inline static constexpr const char *A = "a_tex";
      inline static constexpr const char *B = "b_tex";
      inline static constexpr const char *AInvert = "a_invert";
      inline static constexpr const char *BInvert = "b_invert";
      inline static constexpr const char *Op = "op";
    };
  };

  struct Attributes : public ShaderSpec::Attributes
  {
    bool a_invert = false; // a's value as 1 - value; coverage untouched
    bool b_invert = false;
    int op = 0; // 0 multiply, 1 min, 2 max
  };

  const char *getName() const override
  {
    return tag::Name;
  }

  std::unique_ptr<cvglShader> createShader(const std::string & /*base_path*/) const override
  {
    return std::make_unique<cvglShader>(EMBEDDED_SHADERS.at("basic_vertex.vs"),
                                        EMBEDDED_SHADERS.at("mask_combine.fs"), true);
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
      shader->setInt(tag::uniform::A, 0);
      shader->setInt(tag::uniform::B, 1);
      shader->setBool(tag::uniform::AInvert, attrs->a_invert);
      shader->setBool(tag::uniform::BInvert, attrs->b_invert);
      shader->setInt(tag::uniform::Op, attrs->op);
    }
  }

  std::vector<Parameter> bindParameters(ShaderSpec::Attributes &attributes) const override
  {
    auto &a = static_cast<Attributes &>(attributes);
    static const std::vector<std::string> ops{"multiply", "min", "max"};
    return {
        param::Bool("a/invert", "a's value as 1 - value (0 = off); coverage untouched.",
                    a.a_invert),
        param::Bool("b/invert", "b's value as 1 - value (0 = off); coverage untouched.",
                    a.b_invert),
        param::Choice(
            "op", "How the two values combine where both have data.", ops,
            [&a]() { return ops[std::clamp(a.op, 0, 2)]; },
            [&a](const std::string &v)
            {
              for (size_t i = 0; i < ops.size(); ++i)
                if (ops[i] == v)
                {
                  a.op = int(i);
                  return;
                }
              std::cerr << "\033[1;33m[mask_combine] /mask_combine/op: unknown op '" << v
                        << "' (multiply, min, max); unchanged\033[0m" << std::endl;
            }),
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
