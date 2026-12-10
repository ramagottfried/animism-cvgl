#include "gl/scene/Scene.hpp"
#include "gl/scene/SceneHelpers.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>

using scene_helpers::canonicalPath;
using scene_helpers::readTextFile;
using scene_helpers::printShaderLog;

void Scene::defineShaderSpecs()
{
  m_shader_specs[SolidShaderSpec::tag::Name] = std::make_unique<SolidShaderSpec>();
  m_shader_specs[ScreenShaderSpec::tag::Name] = std::make_unique<ScreenShaderSpec>();
  m_shader_specs[LineExtrudeShaderSpec::tag::Name] = std::make_unique<LineExtrudeShaderSpec>();
  m_shader_specs[FillShaderSpec::tag::Name] = std::make_unique<FillShaderSpec>();
  m_shader_specs[FeedbackShaderSpec::tag::Name] = std::make_unique<FeedbackShaderSpec>();
  m_shader_specs[FlowShaderSpec::tag::Name] = std::make_unique<FlowShaderSpec>();
  m_shader_specs[LumakeyShaderSpec::tag::Name] = std::make_unique<LumakeyShaderSpec>();
  m_shader_specs[MixShaderSpec::tag::Name] = std::make_unique<MixShaderSpec>();
  m_shader_specs[MotionShaderSpec::tag::Name] = std::make_unique<MotionShaderSpec>();
  m_shader_specs[CvMaskShaderSpec::tag::Name] = std::make_unique<CvMaskShaderSpec>();
  m_shader_specs[MaskCombineShaderSpec::tag::Name] = std::make_unique<MaskCombineShaderSpec>();
}

std::string Scene::resolveShaderFile(const std::string &rel)
{
  const auto cached = m_resolved.find(rel);
  if (cached != m_resolved.end())
    return cached->second;
  std::string found;
  for (const auto &folder : m_shader_paths)
  {
    const std::filesystem::path candidate = std::filesystem::path(folder) / rel;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(candidate, ec))
      continue;
    if (found.empty())
      found = canonicalPath(candidate);
    else
    {
      std::cout << "[Scene] shader '" << rel << "' is in both " << found << " and "
                << canonicalPath(candidate) << "; using " << found << std::endl;
      break;
    }
  }
  m_resolved[rel] = found;
  return found;
}

void Scene::reportMissingShaderFile(const std::string &rel, const std::string &what) const
{
  std::cerr << "FATAL: built-in shader file '" << rel << "' (" << what
            << ") not found in any shader folder; searched, in order:";
  for (const auto &folder : m_shader_paths)
    std::cerr << " " << folder;
  std::cerr << std::endl;
}

bool Scene::loadShaders()
{
  m_shaders.clear();
  m_builtin_files.clear();

  for (const auto &[name, spec] : m_shader_specs)
  {
    const std::string vRel = spec->vertexFile();
    const std::string fRel = spec->fragmentFile();
    const std::string vPath = resolveShaderFile(vRel);
    const std::string fPath = resolveShaderFile(fRel);
    for (const auto &[rel, path] : {std::pair{vRel, vPath}, std::pair{fRel, fPath}})
    {
      if (!path.empty())
        continue;
      reportMissingShaderFile(rel, name);
      return false;
    }

    std::string vSrc, fSrc;
    if (!readTextFile(vPath, vSrc) || !readTextFile(fPath, fSrc))
    {
      std::cerr << "FATAL: cannot read shader '" << name << "': " << vPath << ", " << fPath
                << std::endl;
      return false;
    }

    auto shader = std::make_unique<Shader>(vSrc, fSrc, true);
    if (!shader->getProgram())
    {
      std::cerr << "FATAL: shader '" << name << "' failed to compile: " << vPath << ", " << fPath
                << std::endl;
      printShaderLog(*shader);
      return false;
    }
    m_builtin_files[name] = {vPath, fPath};
    m_shaders[name] = std::move(shader);
  }

  std::cout << "All shaders loaded successfully." << std::endl;
  return true;
}

void Scene::ShaderFileListener::handleFileAction(efsw::WatchID, const std::string &dir,
                                                     const std::string &filename,
                                                     efsw::Action action, std::string)
{
  if (action != efsw::Actions::Add && action != efsw::Actions::Modified &&
      action != efsw::Actions::Moved)
    return;
  m_scene->shaderFileChanged((std::filesystem::path(dir) / filename).string());
}

void Scene::watchShaders()
{
  m_shader_listener = std::make_unique<ShaderFileListener>(this);
  m_shader_watcher = std::make_unique<efsw::FileWatcher>();
  for (const std::string &folder : m_shader_paths)
  {
    if (m_shader_watcher->addWatch(folder, m_shader_listener.get(), true) < 0)
      std::cerr << "[Scene] cannot watch shader folder " << folder << std::endl;
  }
  m_shader_watcher->watch();
}

void Scene::shaderFileChanged(const std::string &path)
{
  std::lock_guard<std::mutex> lock(m_reload_lock);
  m_changed_files.insert(path);
}

void Scene::reloadBuiltIn(const std::string &name)
{
  const auto files = m_builtin_files.find(name);
  if (files == m_builtin_files.end())
    return;
  std::string vSrc, fSrc;
  if (!readTextFile(files->second.first, vSrc) || !readTextFile(files->second.second, fSrc))
  {
    std::cerr << "[Scene] " << name << ": cannot read " << files->second.first << " or "
              << files->second.second << "; old program kept" << std::endl;
    return;
  }
  auto shader = std::make_unique<Shader>(vSrc, fSrc, true);
  if (!shader->getProgram())
  {
    std::cerr << "[Scene] " << name << ": " << files->second.first << ", "
              << files->second.second << " failed to compile; old program kept" << std::endl;
    printShaderLog(*shader);
    return;
  }
  m_renderer->registerShader(name, std::move(shader));
  std::cout << "[Scene] " << name << ": reloaded" << std::endl;
}

void Scene::applyShaderChanges()
{
  std::set<std::string> changed;
  {
    std::lock_guard<std::mutex> lock(m_reload_lock);
    changed.swap(m_changed_files);
  }
  if (changed.empty())
    return;

  std::set<std::string> paths;
  for (const std::string &raw : changed)
    paths.insert(canonicalPath(raw));
  std::vector<std::string> folders;
  for (const std::string &folder : m_shader_paths)
    folders.push_back(canonicalPath(folder));

  const bool preludeChanged = paths.count(m_prelude_path) > 0;
  if (preludeChanged && !readTextFile(m_prelude_path, m_prelude))
    std::cerr << "[Scene] cannot read the ISF prelude: " << m_prelude_path << std::endl;

  std::set<std::string> done; // operations recompiled in this batch
  for (const std::string &path : paths)
  {
    bool handled = false;
    for (const auto &[name, files] : m_builtin_files)
      if (path == files.first || path == files.second)
      {
        reloadBuiltIn(name);
        handled = true;
      }
    if (handled || path == m_prelude_path)
      continue;
    for (UserOperation &op : m_ops)
      if (op.path == path)
      {
        reloadOperation(op);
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
    if (std::any_of(m_ops.begin(), m_ops.end(),
                    [&](const UserOperation &op) { return op.name == stem; }))
      continue;
    if (m_told_new.insert(path).second)
      std::cout << "[Scene] " << path << ": new shader: restart to load" << std::endl;
  }

  if (preludeChanged)
    for (UserOperation &op : m_ops)
      if (op.desc && !done.count(op.name))
        reloadOperation(op);
}
