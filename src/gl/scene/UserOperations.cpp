#include "gl/scene/UserOperations.hpp"
#include "gl/FillMesh.hpp"
#include "gl/scene/SceneHelpers.hpp"
#include "params/ParameterHelpers.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <set>

using scene_helpers::canonicalPath;
using scene_helpers::oscAddr;
using scene_helpers::printShaderLog;
using scene_helpers::readTextFile;

namespace
{
bool nameFits(const std::string &stem)
{
  return !stem.empty() && stem[0] != '_' &&
         std::all_of(stem.begin(), stem.end(), [](char c)
                     { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
}

// Not an operation's name: a /chain word, and the source and screen names.
bool reservedName(const std::string &stem)
{
  static const char *const words[] = {"lumakey", "mask_combine", "feedback", "mix",      "screen",
                                      "motion",  "reset",        "target",   "settings", "print"};
  return std::any_of(std::begin(words), std::end(words),
                     [&](const char *w) { return stem == w; }) ||
         stem.compare(0, 3, "cv_") == 0 || stem.compare(0, 6, "camera") == 0;
}

// Header line numbers in a compile log are the file's own.
constexpr int kIsfLineAdjust = 0;
} // namespace

void UserOperations::load(ShaderLibrary &library, const std::set<std::string> &owned)
{
  std::string vertexSource;
  if (!readTextFile(library.resolveShaderFile("engine/basic_vertex.vs"), vertexSource))
  {
    std::cerr << "[Scene] cannot read engine/basic_vertex.vs; no operation is loaded"
              << std::endl;
    return;
  }

  std::map<std::string, std::string> claimed; // name -> the file that has it
  for (const std::string &folder : library.folders())
  {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end;
         it.increment(ec))
    {
      std::error_code fec;
      if (it->is_regular_file(fec) && it->path().extension() == ".fs")
        files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());

    for (const std::filesystem::path &file : files)
    {
      const std::string path = canonicalPath(file);
      const std::string name = file.stem().string();
      auto refuse = [&](const std::string &why)
      { std::cerr << "[Scene] " << path << ": " << why << "; not loaded" << std::endl; };

      if (!nameFits(name))
      {
        refuse("'" + name + "' is not a name ([a-z0-9_]+, not starting with _)");
        continue;
      }
      if (reservedName(name))
      {
        refuse("'" + name + "' is reserved");
        continue;
      }
      if (owned.count(name))
      {
        refuse("'" + name + "' is another subsystem's address");
        continue;
      }
      if (const auto c = claimed.find(name); c != claimed.end())
      {
        std::cout << "[Scene] operation '" << name << "' is in both " << c->second << " and "
                  << path << "; using " << c->second << std::endl;
        continue;
      }
      std::string text;
      if (!readTextFile(path, text))
      {
        refuse("cannot read it");
        continue;
      }
      if (!hasIsfHeader(text))
      {
        refuse("not an operation: no ISF header");
        continue;
      }

      claimed[name] = path;
      Operation op;
      op.name = name;
      op.path = path;
      IsfDesc desc;
      std::string error;
      if (!parseIsf(text, desc, error))
      {
        std::cerr << "[Scene] " << path << ": " << error << std::endl;
        m_list.push_back(std::move(op));
        continue;
      }
      for (const IsfInput &in : desc.inputs)
      {
        if (in.type == IsfType::Image)
          continue;
        Value &v = op.values[in.name];
        const auto first = [](const std::optional<std::vector<double>> &d, size_t i)
        { return float((*d)[i]); };
        switch (in.type)
        {
        case IsfType::Float:
          v.v.x = in.def ? first(in.def, 0) : (in.min ? first(in.min, 0) : 0.0f);
          break;
        case IsfType::Bool:
          v.i = in.def && (*in.def)[0] != 0.0 ? 1 : 0;
          break;
        case IsfType::Long:
          v.i = in.def ? int((*in.def)[0]) : (in.min ? int((*in.min)[0]) : 0);
          break;
        case IsfType::Color:
          v.v = in.def ? glm::vec4(first(in.def, 0), first(in.def, 1), first(in.def, 2),
                                   first(in.def, 3))
                       : glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
          break;
        case IsfType::Point2D:
          v.v = in.def ? glm::vec4(first(in.def, 0), first(in.def, 1), 0.0f, 0.0f)
                       : glm::vec4(0.0f);
          break;
        case IsfType::Image:
          break;
        }
      }
      if (desc.persistent)
        op.clear_pending = std::make_unique<std::atomic<bool>>(false);
      auto program = std::make_unique<Shader>(
          vertexSource, assembleSource(desc, text, library.prelude(), kIsfLineAdjust), true);
      if (program->getProgram())
        op.program = std::move(program);
      else
      {
        std::cerr << "[Scene] " << path << ": failed to compile" << std::endl;
        printShaderLog(*program);
      }
      op.desc = std::move(desc);
      m_list.push_back(std::move(op));
    }
  }
  if (!m_list.empty())
    std::cout << "[Scene] " << m_list.size() << " user operation(s) loaded" << std::endl;
}

void UserOperations::reload(Operation &op, ShaderLibrary &library)
{
  std::string text;
  if (!readTextFile(op.path, text))
  {
    std::cerr << "[Scene] " << op.path << ": cannot read it; old program kept" << std::endl;
    return;
  }
  IsfDesc desc;
  std::string error;
  if (!parseIsf(text, desc, error))
  {
    std::cerr << "[Scene] " << op.path << ": " << error << "; old program kept" << std::endl;
    return;
  }

  using Pair = std::pair<std::string, int>;
  std::set<Pair> now, before;
  for (const IsfInput &in : desc.inputs)
    now.insert({in.name, int(in.type)});
  if (op.desc)
    for (const IsfInput &in : op.desc->inputs)
      before.insert({in.name, int(in.type)});
  if (now != before)
  {
    std::cerr << "[Scene] " << op.name << ": inputs changed: restart to apply (" << op.path
              << ")" << std::endl;
    return;
  }
  if (desc.persistent != op.persistent())
  {
    std::cerr << "[Scene] " << op.name << ": PERSISTENT changed: restart to apply (" << op.path
              << ")" << std::endl;
    return;
  }

  std::string vertexSource;
  if (!readTextFile(library.resolveShaderFile("engine/basic_vertex.vs"), vertexSource))
  {
    std::cerr << "[Scene] " << op.path << ": cannot read engine/basic_vertex.vs" << std::endl;
    return;
  }
  auto program = std::make_unique<Shader>(
      vertexSource, assembleSource(desc, text, library.prelude(), kIsfLineAdjust), true);
  if (!program->getProgram())
  {
    std::cerr << "[Scene] " << op.path << ": failed to compile; old program kept"
              << std::endl;
    printShaderLog(*program);
    return;
  }

  bool metaChanged = false;
  if (op.desc)
    for (const IsfInput &a : desc.inputs)
      for (const IsfInput &b : op.desc->inputs)
        if (a.name == b.name && (a.label != b.label || a.def != b.def || a.min != b.min ||
                                 a.max != b.max))
          metaChanged = true;
  op.program = std::move(program);
  op.desc = std::move(desc);
  std::cout << "[Scene] " << op.name << ": reloaded" << std::endl;
  if (metaChanged)
    std::cout << "[Scene] " << op.name
              << ": ranges, defaults or labels changed: they apply at restart" << std::endl;
}

void UserOperations::applyChanges(const ShaderLibrary::Changes &changes, ShaderLibrary &library)
{
  if (changes.files.empty() && !changes.prelude)
    return;
  std::vector<std::string> folders;
  for (const std::string &folder : library.folders())
    folders.push_back(canonicalPath(folder));

  std::set<std::string> done; // operations recompiled in this batch
  for (const std::string &path : changes.files)
  {
    bool handled = false;
    for (Operation &op : m_list)
      if (op.path == path)
      {
        reload(op, library);
        done.insert(op.name);
        handled = true;
      }
    if (handled)
      continue;

    const std::filesystem::path fp(path);
    if (fp.extension() != ".fs" ||
        std::find(folders.begin(), folders.end(), fp.parent_path().string()) == folders.end())
      continue;
    const std::string stem = fp.stem().string();
    if (indexOf(stem) >= 0)
      continue;
    if (m_told_new.insert(path).second)
      std::cout << "[Scene] " << path << ": new shader: restart to load" << std::endl;
  }

  if (changes.prelude)
    for (Operation &op : m_list)
      if (op.desc && !done.count(op.name))
        reload(op, library);
}

int UserOperations::indexOf(const std::string &name) const
{
  for (size_t i = 0; i < m_list.size(); ++i)
    if (m_list[i].name == name)
      return int(i);
  return -1;
}

// A value's pointer stays valid: values is made by load and m_list does not change size after it.
std::vector<Parameter> UserOperations::parameters(const ImageParameter &image)
{
  std::vector<Parameter> out;
  for (Operation &op : m_list)
  {
    if (!op.desc)
      continue;
    if (op.persistent())
    {
      std::atomic<bool> *flag = op.clear_pending.get();
      out.push_back(param::Trigger(oscAddr(op.name + "/clear"),
                                   "Empty the last frame it reads, at its next run.",
                                   [flag]() { *flag = true; }));
    }
    for (const IsfInput &in : op.desc->inputs)
    {
      const std::string address = oscAddr(op.name + "/" + in.name);
      auto describe = [&](const char *type)
      { return (in.label.empty() ? in.name : in.label) + " [" + type + "]"; };
      if (in.type == IsfType::Image)
      {
        out.push_back(image(op.name + "/" + in.name, describe("image")));
        continue;
      }
      Value *v = &op.values.at(in.name);
      auto at = [](const std::optional<std::vector<double>> &d, size_t i, float fallback)
      { return d ? float((*d)[i]) : fallback; };
      switch (in.type)
      {
      case IsfType::Float:
        out.push_back(param::Float(
            address, describe("float"), [v]() { return v->v.x; }, [v](float x) { v->v.x = x; },
            at(in.min, 0, 0.0f), at(in.max, 0, 1.0f)));
        break;
      case IsfType::Bool:
        out.push_back(param::Bool(
            address, describe("bool"), [v]() { return v->i != 0; },
            [v](bool x) { v->i = x ? 1 : 0; }));
        break;
      case IsfType::Long:
        out.push_back(param::Int(
            address, describe("long"), [v]() { return v->i; }, [v](int x) { v->i = x; },
            at(in.min, 0, 0.0f), at(in.max, 0, 10.0f)));
        break;
      case IsfType::Color:
        out.push_back(param::Color(address, describe("color"), v->v));
        break;
      case IsfType::Point2D:
      {
        // One range for both components.
        const float lo = in.min ? std::min(float((*in.min)[0]), float((*in.min)[1])) : 0.0f;
        const float hi = in.max ? std::max(float((*in.max)[0]), float((*in.max)[1])) : 1.0f;
        out.push_back(param::FloatArray(
            address, describe("point2D"), [v]() { return std::vector<float>{v->v.x, v->v.y}; },
            [v](const OSCAtomVector &m)
            {
              if (m.size() < 2)
                return;
              v->v.x = m.get<float>(0);
              v->v.y = m.get<float>(1);
            },
            lo, hi));
        break;
      }
      case IsfType::Image:
        break;
      }
    }
  }
  return out;
}

void UserOperations::clearMade()
{
  for (Operation &op : m_list)
    op.made = false;
}

void UserOperations::freeUnlisted(const std::vector<scene_plan::ChainEntry> &chain)
{
  for (size_t i = 0; i < m_list.size(); ++i)
  {
    const bool listed =
        std::any_of(chain.begin(), chain.end(), [&](const scene_plan::ChainEntry &e)
                    { return e.kind == scene_plan::EntryKind::User && e.op == int(i); });
    if (!listed)
    {
      m_list[i].target.reset();
      m_list[i].last.reset();
    }
  }
}

GLuint UserOperations::outputTexture(int index) const
{
  const Operation &op = m_list[index];
  return op.made && op.target ? op.target->getTexID() : 0;
}

void UserOperations::clearTrails()
{
  for (Operation &op : m_list)
    if (op.persistent() && op.clear_pending)
      *op.clear_pending = true;
}

// An operation's shader over the screen into its target; every pixel is written. Its image inputs
// are units 0..k-1 in file order, the units after them hold no data.
void UserOperations::run(int index, const Images &images, const scene_plan::RenderInfo &info)
{
  Operation &op = m_list[index];
  const int w = info.screen_size.x, h = info.screen_size.y;
  const bool persistent = op.persistent();
  if (!op.target)
  {
    op.target = std::make_unique<Framebuffer>(w, h, persistent ? GL_RGBA32F : GL_RGBA16F);
    if (persistent)
    {
      op.last = std::make_unique<Framebuffer>(w, h, GL_RGBA32F);
      *op.clear_pending = true; // a new pair holds whatever the memory held
    }
  }
  if (persistent)
  {
    if (op.clear_pending->exchange(false))
    {
      op.target->clear();
      op.last->clear();
    }
    std::swap(op.target, op.last);
  }

  op.target->bind();
  glDisable(GL_BLEND); // bind() turns it on
  Shader &shader = *op.program;
  shader.use();
  for (int k = 0; k < kImages; ++k)
  {
    const std::string n = std::to_string(k);
    shader.setInt("_isf_tex" + n, k);
    shader.setInt("_isf_ch" + n, images[k].channels);
    shader.setMat3("_isf_map" + n, images[k].map);
    shader.setVec4("_isf_bnd" + n, images[k].bounds);
    shader.setInt("_isf_pm" + n, images[k].premultiplied ? 1 : 0);
    // Every sampler needs a complete texture, used or not.
    glActiveTexture(GL_TEXTURE0 + k);
    glBindTexture(GL_TEXTURE_2D, images[k].channels > 0 ? images[k].id : info.no_color);
  }
  shader.setInt("_isf_last", kImages);
  glActiveTexture(GL_TEXTURE0 + kImages);
  glBindTexture(GL_TEXTURE_2D, persistent ? op.last->getTexID() : info.no_color);
  shader.setMat4(common_uniform::TransformMatrix, glm::mat4(1.0f));
  shader.setVec2("RENDERSIZE", glm::vec2(float(w), float(h)));
  shader.setFloat("TIME", float(info.scene_time));
  shader.setFloat("TIMEDELTA", info.dt);
  shader.setInt("FRAMEINDEX", int(info.frame_index));
  for (const IsfInput &in : op.desc->inputs)
  {
    const auto it = op.values.find(in.name);
    if (in.type == IsfType::Image || it == op.values.end())
      continue;
    const Value &val = it->second;
    switch (in.type)
    {
    case IsfType::Float:
      shader.setFloat(in.name, val.v.x);
      break;
    case IsfType::Bool:
      shader.setBool(in.name, val.i != 0);
      break;
    case IsfType::Long:
      shader.setInt(in.name, val.i);
      break;
    case IsfType::Color:
      shader.setVec4(in.name, val.v);
      break;
    case IsfType::Point2D:
      shader.setVec2(in.name, val.v.x, val.v.y);
      break;
    case IsfType::Image:
      break;
    }
  }
  info.quad.draw(GL_TRIANGLES);
  glActiveTexture(GL_TEXTURE0);
  op.made = true;
}
