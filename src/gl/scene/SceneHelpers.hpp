#pragma once

#include "gl/scene/Scene.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace scene_helpers
{
// The scene's address for `rest`: oscAddr("mix/a") is "/gl/mix/a". kOscRoot is the one place
// the root is written for addresses the scene composes or quotes.
inline std::string oscAddr(const std::string &rest)
{
  return std::string(Scene::kOscRoot) + "/" + rest;
}

inline std::string canonicalPath(const std::filesystem::path &p)
{
  std::error_code ec;
  const auto abs = std::filesystem::absolute(p, ec);
  const auto canon = std::filesystem::weakly_canonical(ec ? p : abs, ec);
  return (ec ? p : canon).string();
}

inline bool readTextFile(const std::string &path, std::string &out)
{
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return false;
  std::stringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

// A failed compile's GL log, indented under the line naming the file. An operation's line numbers
// are its file's own (the #line directive), so the log alone says where the error is.
inline void printShaderLog(const Shader &shader)
{
  std::istringstream lines(shader.log());
  for (std::string line; std::getline(lines, line);)
    std::cerr << "  " << line << std::endl;
}
} // namespace scene_helpers
