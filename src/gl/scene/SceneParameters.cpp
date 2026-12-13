// Scene: the built-in parameters.
#include "gl/scene/Scene.hpp"
#include "gl/scene/SceneHelpers.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include "params/ParameterHelpers.hpp"
#include <iostream>

using scene_helpers::oscAddr;
using scene_plan::Names;

namespace
{
// The segment directly after the root: "/gl/mix/amount" -> "mix". "" if the address is not
// under the root.
std::string segmentAfterRoot(const std::string &address)
{
  const std::string root = oscAddr("");
  if (address.compare(0, root.size(), root) != 0)
    return "";
  return address.substr(root.size(), address.find('/', root.size()) - root.size());
}
} // namespace

void Scene::loadOperations()
{
  std::set<std::string> owned;
  for (const Parameter &p : builtInParameters())
    owned.insert(segmentAfterRoot(p.address));
  m_operations.load(m_library, owned);
}

std::map<std::string, std::vector<std::string>> Scene::operationImages() const
{
  std::map<std::string, std::vector<std::string>> out;
  for (const auto &op : m_operations.list())
  {
    if (!op.desc)
      continue;
    auto &names = out[op.name];
    for (const IsfInput &in : op.desc->inputs)
      if (in.type == IsfType::Image)
        names.push_back(in.name);
  }
  return out;
}

std::vector<std::string> Scene::sourceNames() const
{
  std::vector<std::string> out{"camera"};
  for (int n = 0; n < m_sources.cameraCount(); ++n)
    out.push_back("camera_" + std::to_string(n));
  for (const auto &n : m_sources.cvTexNames())
    out.push_back("cv_" + n);
  return out;
}

std::map<std::string, std::string> Scene::operationDescriptions() const
{
  std::map<std::string, std::string> out;
  for (const auto &op : m_operations.list())
    if (op.desc && !op.desc->description.empty())
      out[op.name] = op.desc->description;
  return out;
}

std::vector<Parameter> Scene::getParameters()
{
  std::vector<Parameter> params = builtInParameters();
  // An operation's image input is one of the scene's tex names.
  const Choices tex_choices = [this]() { return texChoices(); };
  std::vector<Parameter> ops = m_operations.parameters(
      [&](const std::string &key, const std::string &description)
      {
        return nameParam(oscAddr(key), description + ": any tex name (\"\" = no data)", tex_choices,
                         [key](Names &n) -> std::string & { return n.op_images[key]; });
      });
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
    if (m_library.specs().count(drawable.shader_name))
    {
      const auto &spec = m_library.specs().at(drawable.shader_name);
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
    for (auto &p :
         m_library.specs().at(FeedbackShaderSpec::tag::Name)->bindParameters(*m_feedback_attrs))
    {
      p.address = "/gl/feedback/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  for (auto &p : m_flow.parameters())
    final_params.push_back(std::move(p));
  if (m_mix_attrs)
  {
    for (auto &p : m_library.specs().at(MixShaderSpec::tag::Name)->bindParameters(*m_mix_attrs))
    {
      p.address = "/gl/mix/" + p.address;
      final_params.push_back(std::move(p));
    }
  }
  for (auto &m : m_masks)
  {
    for (auto &p : m_library.specs().at(m.shader)->bindParameters(*m.attrs))
    {
      p.address = oscAddr(m.name + "/" + p.address);
      final_params.push_back(std::move(p));
    }
  }
  std::string chain_help =
      "The targets and operations in run order, separated by spaces: targets are names of your "
      "own starting with _ ([a-z0-9_]+ after it, up to 8), the operations lumakey, mask_combine, "
      "feedback and mix (listing feedback switches the loop on). The screen is implicit and last.";
  if (!m_operations.list().empty())
  {
    chain_help += " User operations:";
    for (const UserOperations::Operation &op : m_operations.list())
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
  final_params.push_back(param::Trigger("/gl/feedback/clear",
                                        "Empty the loop's trails, at its next run.",
                                        [this]() { m_loop_clear = true; }));
  final_params.push_back(param::Trigger(
      "/gl/clear",
      "Empty all trails: the loop's and every persistent operation's, at their next run.",
      [this]()
      {
        m_loop_clear = true;
        m_operations.clearTrails();
      }));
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
      },
      ParamType::FLOAT_ARRAY));

  // lua_bezier
  final_params.push_back(param::Int(
      "/gl/lua_bezier/resolution", "Set bezier curve resolution.",
      [this]
      {
        std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
        return m_lua_bezier_resolution;
      },
      [this](int v)
      {
        std::lock_guard<std::mutex> lock(m_lua_geometry_lock);
        m_lua_bezier_resolution = v;
      },
      1, 256));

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
      },
      ParamType::FLOAT_ARRAY));

  for (auto &p : m_sources.parameters())
    final_params.push_back(std::move(p));

  return final_params;
}
