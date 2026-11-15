#pragma once

#include "EmbeddedShaders.h"
#include "ShaderSpec.hpp"
#include "cvglConversions.hpp"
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

  std::vector<ShaderParameterDef> getShaderParameterDefs() const override
  {
    std::vector<ShaderParameterDef> defs;
    defs.push_back({"color", "Set solid color (RGBA).", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                        {
                          auto rgba = cvgl::getRGBA(const_cast<OSCAtomVector &>(v));
                          if (rgba.size() == 4)
                            attrs->color = glm::vec4(rgba[0], rgba[1], rgba[2], rgba[3]);
                        }
                      };
                    },
                    ParamType::COLOR,
                    nullptr,
                    [](void *attrs_untyped) {
                      return [attrs_untyped]() -> std::vector<float> {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          return {attrs->color.r, attrs->color.g, attrs->color.b, attrs->color.a};
                        return {1.f, 1.f, 1.f, 1.f};
                      };
                    }});
    return defs;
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

  std::vector<ShaderParameterDef> getShaderParameterDefs() const override
  {
    std::vector<ShaderParameterDef> defs;
    defs.push_back({"brightness", "Adjusts screen brightness.", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          attrs->brightness = v.getFloat();
                      };
                    },
                    ParamType::FLOAT,
                    [](void *attrs_untyped) { return [attrs_untyped]() -> float { return static_cast<Attributes*>(attrs_untyped) ? static_cast<Attributes*>(attrs_untyped)->brightness : 0.f; }; },
                    nullptr, -1.0f, 1.0f});
    defs.push_back({"contrast", "Adjusts screen contrast.", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          attrs->contrast = v.getFloat();
                      };
                    },
                    ParamType::FLOAT,
                    [](void *attrs_untyped) { return [attrs_untyped]() -> float { return static_cast<Attributes*>(attrs_untyped) ? static_cast<Attributes*>(attrs_untyped)->contrast : 1.f; }; },
                    nullptr, 0.0f, 2.0f});
    defs.push_back({"saturation", "Adjusts screen saturation.", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          attrs->saturation = v.getFloat();
                      };
                    },
                    ParamType::FLOAT,
                    [](void *attrs_untyped) { return [attrs_untyped]() -> float { return static_cast<Attributes*>(attrs_untyped) ? static_cast<Attributes*>(attrs_untyped)->saturation : 1.f; }; },
                    nullptr, 0.0f, 2.0f});
    defs.push_back({"gamma", "Adjusts screen gamma.", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          attrs->gamma = v.getFloat();
                      };
                    },
                    ParamType::FLOAT,
                    [](void *attrs_untyped) { return [attrs_untyped]() -> float { return static_cast<Attributes*>(attrs_untyped) ? static_cast<Attributes*>(attrs_untyped)->gamma : 1.f; }; },
                    nullptr, 0.0f, 3.0f});

    defs.push_back(
        {"vignette/xyr", "Set vignette position and radius.", [](void *attrs_untyped)
         {
           return [attrs_untyped](const OSCAtomVector &v)
           {
             // Corrected if-statement syntax
             if (auto *attrs = static_cast<Attributes *>(attrs_untyped); attrs && v.size() >= 3)
             {
               attrs->vignette_xyr_aspect = {v.template get<float>(0), v.template get<float>(1),
                                             v.template get<float>(2), 0.0f};
             }
           };
         },
          ParamType::FLOAT_ARRAY,
          nullptr,
          [](void *attrs_untyped) {
            return [attrs_untyped]() -> std::vector<float> {
              if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                return {attrs->vignette_xyr_aspect.x, attrs->vignette_xyr_aspect.y, attrs->vignette_xyr_aspect.z};
              return {0.5f, 0.5f, 1.0f};
            };
          }});

    defs.push_back({"vignette/fadeSize", "Set vignette fade size.", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          attrs->vignette_fadeSize = v.getFloat();
                      };
                    },
                    ParamType::FLOAT,
                    [](void *attrs_untyped) { return [attrs_untyped]() -> float { return static_cast<Attributes*>(attrs_untyped) ? static_cast<Attributes*>(attrs_untyped)->vignette_fadeSize : 0.5f; }; },
                    nullptr, 0.0f, 2.0f});

    // Edge mask: (left, right) and (top, bottom) cut positions in 0-1 image coordinates.
    auto drawRangeDef = [](const char *address, const char *description,
                           glm::vec2 Attributes::*member)
    {
      return ShaderParameterDef{
          address, description,
          [member](void *attrs_untyped)
          {
            return [attrs_untyped, member](const OSCAtomVector &v)
            {
              if (auto *attrs = static_cast<Attributes *>(attrs_untyped); attrs && v.size() >= 2)
                attrs->*member = {v.template get<float>(0), v.template get<float>(1)};
            };
          },
          ParamType::FLOAT_ARRAY, nullptr,
          [member](void *attrs_untyped)
          {
            return [attrs_untyped, member]() -> std::vector<float>
            {
              if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                return {(attrs->*member).x, (attrs->*member).y};
              return {0.0f, 1.0f};
            };
          },
          0.0f, 1.0f};
    };
    defs.push_back(drawRangeDef("drawRange/x", "Visible range left, right (0-1).",
                                &Attributes::drawRange_x));
    defs.push_back(drawRangeDef("drawRange/y", "Visible range top, bottom (0-1).",
                                &Attributes::drawRange_y));

    defs.push_back({"drawRange/feather", "Soft edge width inward from each cut (0 = hard).",
                    [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          attrs->drawRange_feather = v.getFloat();
                      };
                    },
                    ParamType::FLOAT,
                    [](void *attrs_untyped) { return [attrs_untyped]() -> float { return static_cast<Attributes*>(attrs_untyped) ? static_cast<Attributes*>(attrs_untyped)->drawRange_feather : 0.f; }; },
                    nullptr, 0.0f, 0.5f});

    return defs;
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

  std::vector<ShaderParameterDef> getShaderParameterDefs() const override
  {
    std::vector<ShaderParameterDef> defs;
    defs.push_back({"color", "Set line color (RGBA).", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                        {
                          auto rgba = cvgl::getRGBA(const_cast<OSCAtomVector &>(v));
                          if (rgba.size() == 4)
                            attrs->color = glm::vec4(rgba[0], rgba[1], rgba[2], rgba[3]);
                        }
                      };
                    },
                    ParamType::COLOR,
                    nullptr,
                    [](void *attrs_untyped) {
                      return [attrs_untyped]() -> std::vector<float> {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          return {attrs->color.r, attrs->color.g, attrs->color.b, attrs->color.a};
                        return {1.f, 1.f, 1.f, 1.f};
                      };
                    }});
    defs.push_back({"width", "Set line width.", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          attrs->width = v.getFloat();
                      };
                    },
                    ParamType::FLOAT,
                    [](void *attrs_untyped) { return [attrs_untyped]() -> float { return static_cast<Attributes*>(attrs_untyped) ? static_cast<Attributes*>(attrs_untyped)->width : 1.0f; }; },
                    nullptr, 0.5f, 50.0f});
    return defs;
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

  std::vector<ShaderParameterDef> getShaderParameterDefs() const override
  {
    std::vector<ShaderParameterDef> defs;
    defs.push_back({"color", "Set mask overlay color (RGBA).", [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                        {
                          auto rgba = cvgl::getRGBA(const_cast<OSCAtomVector &>(v));
                          if (rgba.size() == 4)
                            attrs->color = glm::vec4(rgba[0], rgba[1], rgba[2], rgba[3]);
                        }
                      };
                    },
                    ParamType::COLOR,
                    nullptr,
                    [](void *attrs_untyped) {
                      return [attrs_untyped]() -> std::vector<float> {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                          return {attrs->color.r, attrs->color.g, attrs->color.b, attrs->color.a};
                        return {1.f, 1.f, 1.f, 1.f};
                      };
                    }});
    defs.push_back({"invert", "Invert the mask display (0=normal, 1=inverted).",
                    [](void *attrs_untyped)
                    {
                      return [attrs_untyped](const OSCAtomVector &v)
                      {
                        if (auto *attrs = static_cast<Attributes *>(attrs_untyped))
                        {
                          attrs->invert = v.getFloat();
                        }
                      };
                    }});
    return defs;
  }
};