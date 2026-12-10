// Scene: the built-in parameters.
#include "gl/scene/Scene.hpp"
#include "gl/scene/SceneHelpers.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include "params/ParameterHelpers.hpp"
#include <iostream>

using scene_helpers::oscAddr;
using scene_plan::Names;

std::vector<Parameter> Scene::getParameters()
{
  std::vector<Parameter> params = builtInParameters();
  std::vector<Parameter> ops = operationParameters();
  params.insert(params.end(), std::make_move_iterator(ops.begin()),
                std::make_move_iterator(ops.end()));
  return params;
}

Parameter Scene::nameParam(std::string address, const std::string &description,
                               const Choices &choices, Field field)
{
  return param::Choice(
      std::move(address), description, choices,
      [this, field]()
      {
        std::lock_guard<std::mutex> lock(m_names_lock);
        return field(m_names);
      },
      [this, field](const std::string &v)
      {
        std::lock_guard<std::mutex> lock(m_names_lock);
        field(m_names) = v;
      });
}

std::vector<Parameter> Scene::builtInParameters()
{
  std::vector<Parameter> final_params;

  for (auto &[obj_name, drawable] : m_drawables)
  {
    if (drawable.mesh)
    {
      auto mesh_params = drawable.mesh->getParameters();
      final_params.insert(final_params.end(), mesh_params.begin(), mesh_params.end());
    }

    const std::string &prefix = drawable.osc_prefix;

    // Every drawable can be switched on and off. The name is captured, not the map element.
    final_params.push_back(param::Bool(
        oscAddr(prefix + "/enable"), "Enable/disable " + prefix + ".",
        [this, name = obj_name]()
        {
          auto it = m_drawables.find(name);
          return it != m_drawables.end() && it->second.enabled;
        },
        [this, name = obj_name](bool v) { this->setEnabled(name, v); }));

    // Stacking order, on every drawable.
    final_params.push_back(param::Int(
        oscAddr(prefix + "/order"), "Draw order of " + prefix + " (higher draws later, on top).",
        [this, name = obj_name]()
        {
          auto it = m_drawables.find(name);
          return it == m_drawables.end() ? 0 : it->second.draw_order;
        },
        [this, name = obj_name](int v)
        {
          auto it = m_drawables.find(name);
          if (it == m_drawables.end())
            return;
          it->second.draw_order = v;
          m_draw_order_dirty = true;
        },
        -1000.0f, 1000.0f));

    // Where it is drawn: "screen" and/or the targets /chain lists, separated by spaces; "" draws
    // it nowhere.
    final_params.push_back(param::String(
        oscAddr(prefix + "/to"),
        "Where " + prefix +
            " is drawn: screen and/or targets listed in " + oscAddr("chain") +
            ", separated by spaces "
            "(\"\" = nowhere).",
        [this, name = obj_name]()
        {
          std::lock_guard<std::mutex> lock(m_names_lock);
          return m_names.to[name];
        },
        [this, name = obj_name](const std::string &v)
        {
          std::lock_guard<std::mutex> lock(m_names_lock);
          m_names.to[name] = v;
        }));

    // The shader spec binds its parameters to this drawable's attribute block.
    if (m_shader_specs.count(drawable.shader_name))
    {
      const auto &spec = m_shader_specs.at(drawable.shader_name);
      for (auto &p : spec->bindParameters(*drawable.attributes))
      {
        p.address = oscAddr(prefix + "/" + p.address);
        final_params.push_back(std::move(p));
      }
    }
  }

  // Parameters that belong to the scene rather than to one drawable.
  if (m_feedback_attrs)
  {
    for (auto &p : m_shader_specs.at(FeedbackShaderSpec::tag::Name)->bindParameters(*m_feedback_attrs))
    {
      p.address = "/gl/feedback/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  if (m_flow_attrs)
  {
    for (auto &p : m_shader_specs.at(FlowShaderSpec::tag::Name)->bindParameters(*m_flow_attrs))
    {
      p.address = "/gl/flow/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  if (m_mix_attrs)
  {
    for (auto &p : m_shader_specs.at(MixShaderSpec::tag::Name)->bindParameters(*m_mix_attrs))
    {
      p.address = "/gl/mix/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  for (auto &m : m_masks)
  {
    for (auto &p : m_shader_specs.at(m.shader)->bindParameters(*m.attrs))
    {
      p.address = oscAddr(m.name + "/" + p.address);
      final_params.push_back(std::move(p));
    }
  }
  std::string chain_help =
      "The targets and operations in run order, separated by spaces: targets are free names "
      "([a-z0-9_]+, up to 8), the operations lumakey, mask_combine, feedback and mix (listing "
      "feedback switches the loop on). The screen is implicit and last.";
  if (!m_ops.empty())
  {
    chain_help += " User operations:";
    for (const UserOperation &op : m_ops)
      chain_help += " " + op.name +
                    (op.desc && !op.desc->description.empty() ? " (" + op.desc->description + ")"
                                                              : "");
  }
  final_params.push_back(param::String(
      "/gl/chain", chain_help,
      [this]()
      {
        std::lock_guard<std::mutex> lock(m_names_lock);
        return m_names.chain;
      },
      [this](const std::string &v)
      {
        std::lock_guard<std::mutex> lock(m_names_lock);
        m_names.chain = v;
      }));
  // Which mask scales each gain, by name; "" = none. The getter returns the name as set.
  std::vector<std::string> mask_choices{""};
  for (const auto &m : m_masks)
    mask_choices.push_back(m.name);
  // mask_combine's inputs: the masks before it.
  std::vector<std::string> input_choices{""};
  for (const auto &m : m_masks)
  {
    if (m.name == MaskCombineShaderSpec::tag::Name)
      break;
    input_choices.push_back(m.name);
  }
  auto fixed = [](std::vector<std::string> v) -> Choices
  { return [v = std::move(v)]() { return v; }; };
  final_params.push_back(
      nameParam("/gl/feedback/pregain/mask", "Name of the mask on pregain (\"\" = none).",
                fixed(mask_choices), [](Names &n) -> std::string & { return n.pregain; }));
  final_params.push_back(nameParam("/gl/feedback/fb/mask", "Name of the mask on fb (\"\" = none).",
                                   fixed(mask_choices),
                                   [](Names &n) -> std::string & { return n.fb; }));
  final_params.push_back(
      nameParam("/gl/mask_combine/a", "Name of mask_combine's first mask (\"\" = none).",
                fixed(input_choices), [](Names &n) -> std::string & { return n.combine_a; }));
  final_params.push_back(
      nameParam("/gl/mask_combine/b", "Name of mask_combine's second mask (\"\" = none).",
                fixed(input_choices), [](Names &n) -> std::string & { return n.combine_b; }));
  final_params.push_back(nameParam(
      "/gl/feedback/in",
      "The target the loop takes in (\"\" = nothing: the loop holds only its trails).", [this]()
      { return targetChoices(); }, [](Names &n) -> std::string & { return n.feedback_in; }));
  const Choices tex_choices = [this]() { return texChoices(); };
  final_params.push_back(nameParam(
      "/gl/lumakey/in", "The tex lumakey keys: any tex name (\"\" = no data).",
      [this]() { return texChoices(); }, [](Names &n) -> std::string & { return n.lumakey_in; }));
  final_params.push_back(nameParam("/gl/mix/a",
                                   "The tex mix reads as a: any tex name (\"\" = no data).",
                                   tex_choices, [](Names &n) -> std::string & { return n.mix_a; }));
  final_params.push_back(nameParam("/gl/mix/b",
                                   "The tex mix reads as b: any tex name (\"\" = no data).",
                                   tex_choices, [](Names &n) -> std::string & { return n.mix_b; }));
  final_params.push_back(nameParam("/gl/mix/amount/mask",
                                   "The tex that scales mix's amount: its value times its "
                                   "coverage, a colour tex's alpha; no data is 0 (\"\" = no mask).",
                                   tex_choices,
                                   [](Names &n) -> std::string & { return n.mix_mask; }));
  // The tex a layer or fill names: a CV tex, a GL mask, the loop, a target or a camera frame.
  for (int k = 0; k < kConsumers; ++k)
  {
    const std::string what =
        k < 4 ? "layer " + std::to_string(k + 1) + " shows"
              : (k == 4 ? "the contour is filled with" : "the filled hull is filled with");
    final_params.push_back(param::Choice(
        consumerAddress(k),
        "Name of the tex " + what +
            " (cv_<name>: a CV tex; a mask; feedback: the loop; a target listed in " +
            oscAddr("chain") + "; camera: "
            "the analysed frame; camera_<n>: camera n's newest frame; \"\" = none for a layer, its "
            "colour for a fill).",
        tex_choices,
        [this, k]()
        {
          std::lock_guard<std::mutex> lock(m_names_lock);
          return m_names.consumer(k);
        },
        [this, k](const std::string &v)
        {
          std::lock_guard<std::mutex> lock(m_names_lock);
          m_names.consumer(k) = v;
        }));
    if (k < 4)
    {
      // A crop: the layer's alpha is multiplied by what the named tex would show as alpha.
      const std::string layer = "/gl/layer/" + std::to_string(k + 1) + "/mask";
      final_params.push_back(param::Choice(
          layer,
          "Name of the tex that crops layer " + std::to_string(k + 1) +
              ": its value times its coverage, a colour tex's alpha; no data hides (\"\" = no "
              "crop).",
          tex_choices,
          [this, k]()
          {
            std::lock_guard<std::mutex> lock(m_names_lock);
            return m_names.layer_mask[k];
          },
          [this, k](const std::string &v)
          {
            std::lock_guard<std::mutex> lock(m_names_lock);
            m_names.layer_mask[k] = v;
          }));
      auto *attrs = static_cast<FillShaderSpec::Attributes *>(
          m_drawables.at(object::Layer[k]).attributes.get());
      final_params.push_back(param::Bool(layer + "/invert",
                                         "The crop as 1 - mask, coverage included (0 = off).",
                                         attrs->mask_invert));
    }
  }
  final_params.push_back(param::Float("/gl/defect/line/width", "Line width for defects (pixels).",
                                      m_defect.line_width, 0.f, 10.f));
  final_params.push_back(param::Float("/gl/defect/dot/radius", "Dot radius for defects (pixels).",
                                      m_defect.dot_radius, 0.f, 20.f));
  final_params.push_back(param::Float("/gl/defect/min_depth",
                                      "Minimum depth threshold for defects.", m_defect.min_depth,
                                      0.f, 20.f));

  // Lua Drawables
  final_params.push_back(param::Raw(
      "/gl/lua_shape/points", "Set lua shape points (x1,y1,x2,y2,...).",
      [this](const auto &v)
      {
        std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
        m_lua_shape_points.clear();
        size_t count = v.size();
        for (size_t i = 0; i + 1 < count; i += 2)
        {
          m_lua_shape_points.emplace_back(v.template get<float>(i), v.template get<float>(i + 1));
        }
        m_lua_shape_dirty = true;
      }));

  // lua_bezier
  final_params.push_back(param::Raw("/gl/lua_bezier/resolution", "Set bezier curve resolution.",
                                    [this](const auto &v)
                                    {
                                      std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
                                      m_lua_bezier_resolution = v.getInt();
                                    }));

  final_params.push_back(param::Raw(
      "/gl/lua_bezier/points", "Set lua bezier control points (x1,y1,x2,y2,...).",
      [this](const auto &v)
      {
        std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
        m_lua_bezier_points.clear();
        size_t count = v.size();
        for (size_t i = 0; i + 1 < count; i += 2)
        {
          m_lua_bezier_points.emplace_back(v.template get<float>(i), v.template get<float>(i + 1));
        }
        m_lua_bezier_dirty = true;
      }));

  // Where each camera's picture sits in the screen: its area, and the fit inside it.
  for (int id = 0; id < int(m_camera_slots.size()); ++id)
  {
    const std::string base = "/video/" + std::to_string(id);
    final_params.push_back(param::Choice(
        base + "/fit",
        "How camera " + std::to_string(id) +
            "'s picture sits in its area: fit (the whole picture, bars) or fill (covers the area, "
            "crops).",
        std::vector<std::string>{"fit", "fill"},
        [this, id]() { return placementOf(id).fit == Fit::Fill ? std::string("fill") : "fit"; },
        [this, id, address = base + "/fit"](const std::string &v)
        {
          if (v != "fit" && v != "fill")
          {
            std::cerr << "\033[1;33m[Scene] " << address << ": '" << v
                      << "' is not fit or fill; unchanged\033[0m" << std::endl;
            return;
          }
          std::lock_guard<std::mutex> lock(m_placement_lock);
          if (id < int(m_placements.size()))
            m_placements[id].fit = v == "fill" ? Fit::Fill : Fit::Fit;
        }));
    final_params.push_back(param::FloatArray(
        base + "/area",
        "The part of the screen camera " + std::to_string(id) +
            "'s picture is placed in: x y w h in 0-1, top-left origin, Y down (w and h above 0).",
        [this, id]()
        {
          const glm::vec4 a = placementOf(id).area;
          return std::vector<float>{a.x, a.y, a.z, a.w};
        },
        [this, id, address = base + "/area"](const OSCAtomVector &v)
        {
          std::vector<float> values;
          for (size_t i = 0; i < v.size(); ++i)
            values.push_back(v.get<float>(i));
          if (values.size() != 4 || !(values[2] > 0.0f) || !(values[3] > 0.0f))
          {
            std::string text;
            for (float x : values)
              text += (text.empty() ? "" : " ") + std::to_string(x);
            std::cerr << "\033[1;33m[Scene] " << address << ": '" << text
                      << "' is not x y w h with w and h above 0; unchanged\033[0m" << std::endl;
            return;
          }
          std::lock_guard<std::mutex> lock(m_placement_lock);
          if (id < int(m_placements.size()))
            m_placements[id].area = glm::vec4(values[0], values[1], values[2], values[3]);
        },
        0.0f, 1.0f));
  }

  return final_params;
}
