#include "gl/scene/ShaderLibrary.hpp"
#include "gl/Renderer.hpp"
#include "gl/scene/SceneHelpers.hpp"
#include "gl/scene/StandardShaderSpecs.hpp"
#include <filesystem>
#include <iostream>
#include <set>

using scene_helpers::canonicalPath;
using scene_helpers::readTextFile;
using scene_helpers::printShaderLog;

ShaderLibrary::~ShaderLibrary()
{
  // The watcher's thread calls shaderFileChanged: stop it before anything else goes.
  m_watcher.reset();
}

bool ShaderLibrary::init(const std::vector<std::string> &folders)
{
  m_folders = folders;
  m_resolved.clear();
  // 1. Define all the shader blueprints for the application.
  defineShaderSpecs();

  // 2. Load the actual shader programs using the blueprints.
  if (!loadShaders())
  {
    return false;
  }

  // The prelude is read like a built-in's file: without it no operation could compile.
  m_prelude_path = resolveShaderFile("engine/isf_prelude.glsl");
  if (m_prelude_path.empty())
  {
    reportMissingShaderFile("engine/isf_prelude.glsl", "the ISF prelude");
    return false;
  }
  if (!readTextFile(m_prelude_path, m_prelude))
  {
    std::cerr << "FATAL: cannot read the ISF prelude: " << m_prelude_path << std::endl;
    return false;
  }

  return true;
}

void ShaderLibrary::registerPrograms(Renderer &renderer)
{
  for (auto &[name, shader] : m_programs)
    renderer.registerShader(name, std::move(shader));
  m_programs.clear();
}

void ShaderLibrary::defineShaderSpecs()
{
  m_specs[SolidShaderSpec::tag::Name] = std::make_unique<SolidShaderSpec>();
  m_specs[ScreenShaderSpec::tag::Name] = std::make_unique<ScreenShaderSpec>();
  m_specs[LineExtrudeShaderSpec::tag::Name] = std::make_unique<LineExtrudeShaderSpec>();
  m_specs[FillShaderSpec::tag::Name] = std::make_unique<FillShaderSpec>();
  m_specs[FeedbackShaderSpec::tag::Name] = std::make_unique<FeedbackShaderSpec>();
  m_specs[FlowShaderSpec::tag::Name] = std::make_unique<FlowShaderSpec>();
  m_specs[LumakeyShaderSpec::tag::Name] = std::make_unique<LumakeyShaderSpec>();
  m_specs[MixShaderSpec::tag::Name] = std::make_unique<MixShaderSpec>();
  m_specs[MotionShaderSpec::tag::Name] = std::make_unique<MotionShaderSpec>();
  m_specs[CvMaskShaderSpec::tag::Name] = std::make_unique<CvMaskShaderSpec>();
  m_specs[MaskCombineShaderSpec::tag::Name] = std::make_unique<MaskCombineShaderSpec>();
}

std::string ShaderLibrary::resolveShaderFile(const std::string &rel)
{
  const auto cached = m_resolved.find(rel);
  if (cached != m_resolved.end())
    return cached->second;
  std::string found;
  for (const auto &folder : m_folders)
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

void ShaderLibrary::reportMissingShaderFile(const std::string &rel, const std::string &what) const
{
  std::cerr << "FATAL: built-in shader file '" << rel << "' (" << what
            << ") not found in any shader folder; searched, in order:";
  for (const auto &folder : m_folders)
    std::cerr << " " << folder;
  std::cerr << std::endl;
}

bool ShaderLibrary::loadShaders()
{
  m_programs.clear();
  m_builtin_files.clear();

  for (const auto &[name, spec] : m_specs)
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
    m_programs[name] = std::move(shader);
  }

  std::cout << "All shaders loaded successfully." << std::endl;
  return true;
}

void ShaderLibrary::FileListener::handleFileAction(efsw::WatchID, const std::string &dir,
                                                   const std::string &filename, efsw::Action action,
                                                   std::string)
{
  if (action != efsw::Actions::Add && action != efsw::Actions::Modified &&
      action != efsw::Actions::Moved)
    return;
  m_library->shaderFileChanged((std::filesystem::path(dir) / filename).string());
}

void ShaderLibrary::watchShaders()
{
  m_listener = std::make_unique<FileListener>(this);
  m_watcher = std::make_unique<efsw::FileWatcher>();
  for (const std::string &folder : m_folders)
  {
    if (m_watcher->addWatch(folder, m_listener.get(), true) < 0)
      std::cerr << "[Scene] cannot watch shader folder " << folder << std::endl;
  }
  m_watcher->watch();
}

void ShaderLibrary::shaderFileChanged(const std::string &path)
{
  std::lock_guard<std::mutex> lock(m_reload_lock);
  m_changed_files.insert(path);
}

void ShaderLibrary::reloadBuiltIn(Renderer &renderer, const std::string &name)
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
  renderer.registerShader(name, std::move(shader));
  std::cout << "[Scene] " << name << ": reloaded" << std::endl;
}

ShaderLibrary::Changes ShaderLibrary::applyShaderChanges(Renderer &renderer)
{
  std::set<std::string> changed;
  {
    std::lock_guard<std::mutex> lock(m_reload_lock);
    changed.swap(m_changed_files);
  }
  Changes out;
  if (changed.empty())
    return out;

  std::set<std::string> paths;
  for (const std::string &raw : changed)
    paths.insert(canonicalPath(raw));

  out.prelude = paths.count(m_prelude_path) > 0;
  if (out.prelude && !readTextFile(m_prelude_path, m_prelude))
    std::cerr << "[Scene] cannot read the ISF prelude: " << m_prelude_path << std::endl;

  for (const std::string &path : paths)
  {
    bool handled = false;
    for (const auto &[name, files] : m_builtin_files)
      if (path == files.first || path == files.second)
      {
        reloadBuiltIn(renderer, name);
        handled = true;
      }
    if (!handled && path != m_prelude_path)
      out.files.push_back(path);
  }
  return out;
}
