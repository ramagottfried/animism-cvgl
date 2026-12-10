#pragma once

#include "gl/Shader.hpp"
#include "gl/ShaderSpec.hpp"
#include <efsw/efsw.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class Renderer;

// The shader folders and what is read from them: the built-in ShaderSpecs and their programs, the
// ISF prelude, and reload on save. Owned by Scene. GL thread, except shaderFileChanged, which any
// thread (the watcher's) may call.
class ShaderLibrary
{
public:
  using Specs = std::unordered_map<std::string, std::unique_ptr<ShaderSpec>>;

  ~ShaderLibrary();

  // Once, from Scene::init. folders: the shader folders in priority order. Defines the built-in
  // specs, compiles each one's program from the first <folder>/<file> that exists, and reads
  // engine/isf_prelude.glsl. False, with a FATAL line, when a built-in or the prelude has no file
  // or cannot be read, or a built-in fails to compile.
  bool init(const std::vector<std::string> &folders);
  // Moves every program init compiled into the renderer, under its spec's name. Once, after init.
  void registerPrograms(Renderer &renderer);

  // The built-in specs by name; fixed after init.
  const Specs &specs() const
  {
    return m_specs;
  }
  // The folders init was given, in priority order.
  const std::vector<std::string> &folders() const
  {
    return m_folders;
  }
  // engine/isf_prelude.glsl's text, put into every operation's source; re-read when it changes.
  const std::string &prelude() const
  {
    return m_prelude;
  }
  // The canonical path of the first <folder>/<rel> that is a regular file, "" when none; a later
  // folder holding it too prints one line naming both (once per rel).
  std::string resolveShaderFile(const std::string &rel);

  // One watcher over every folder (recursive). A change is noted on the watcher's thread and acted
  // on by the next applyShaderChanges.
  void watchShaders();
  // Notes a changed file for the next applyShaderChanges; any thread.
  void shaderFileChanged(const std::string &path);

  // The files noted since the last call that are neither a built-in's file nor the prelude, and
  // whether the prelude was among them.
  struct Changes
  {
    std::vector<std::string> files; // canonical, sorted
    bool prelude = false;           // the prelude changed (and has been re-read)
  };
  // GL thread, once per render: re-reads the prelude when it changed, recompiles each built-in
  // whose file changed (into renderer; a failure keeps the old program), and returns the rest.
  Changes applyShaderChanges(Renderer &renderer);

private:
  void defineShaderSpecs();
  bool loadShaders();
  void reportMissingShaderFile(const std::string &rel, const std::string &what) const;
  void reloadBuiltIn(Renderer &renderer, const std::string &name);

  Specs m_specs;
  // The built-ins' programs, compiled by init and moved out by registerPrograms.
  std::unordered_map<std::string, std::unique_ptr<Shader>> m_programs;
  std::vector<std::string> m_folders;
  std::map<std::string, std::string> m_resolved; // rel -> resolveShaderFile's answer
  // engine/isf_prelude.glsl: its resolved path and text.
  std::string m_prelude_path, m_prelude;
  // Built-in spec name -> (vertex, fragment) resolved paths, canonical.
  std::map<std::string, std::pair<std::string, std::string>> m_builtin_files;

  std::mutex m_reload_lock;
  std::set<std::string> m_changed_files; // guarded by m_reload_lock
  // The listener is declared before the watcher so the watcher, whose destructor joins its
  // thread, is destroyed first; ~ShaderLibrary stops the watcher before any member goes.
  class FileListener : public efsw::FileWatchListener
  {
  public:
    explicit FileListener(ShaderLibrary *library) : m_library(library)
    {
    }
    void handleFileAction(efsw::WatchID watchid, const std::string &dir,
                          const std::string &filename, efsw::Action action,
                          std::string oldFilename) override;

  private:
    ShaderLibrary *m_library;
  };
  std::unique_ptr<FileListener> m_listener;
  std::unique_ptr<efsw::FileWatcher> m_watcher;
};
