#pragma once

// Include standard headers
#include <fstream>
#include <iostream>
#include <sstream>
#include <unordered_map>
#include <vector>

#define GL_SILENCE_DEPRECATION
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>

#define GLM_ENABLE_EXPERIMENTAL 1
#include <glm/gtx/transform.hpp> // after <glm/glm.hpp>

// #include "opencv2/core/utility.hpp"

class cvglShader
{
public:
  cvglShader()
  {
  }
  cvglShader(GLuint id) : m_shaderProgram(id), freeShader(false)
  {
  }
  cvglShader(const char *vertex_file_path, const char *fragment_file_path)
      : cvglShader(std::string(vertex_file_path), std::string(fragment_file_path), "")
  {
  }
  cvglShader(const std::string &vertex_file_path, const std::string &fragment_file_path);
  cvglShader(const std::string &vertex_file_path, const std::string &fragment_file_path,
             const std::string &geometry_file_path);
  // Source-based constructor
  cvglShader(const std::string &vSrc, const std::string &fSrc, bool isSource);
  cvglShader(const std::string &vSrc, const std::string &fSrc, const std::string &gSrc,
             bool isSource);

  // Rule of Five: Disable copying, implement moving.
  cvglShader(const cvglShader &) = delete;
  cvglShader &operator=(const cvglShader &) = delete;

  // Move constructor
  cvglShader(cvglShader &&other) noexcept;

  // Move assignment operator
  cvglShader &operator=(cvglShader &&other) noexcept;

  ~cvglShader()
  {
    if (m_shaderProgram && freeShader)
      glDeleteProgram(m_shaderProgram);
  }
  int loadShaderFiles(const std::string &vertex_file_path, const std::string &fragment_file_path,
                      const std::string &geometry_file_path);

  int loadShaders(const char *vertex_src, const char *fragment_src);

  int loadShaders(const char *vertex_src, const char *fragment_src, const char *geometry_src);

  // Why the last compile or link failed: the GL info log, each line headed by its stage
  // ("fragment: ERROR: 0:14: ..."). Empty when it succeeded. Printed by whoever knows the files
  // (cvglScene, loadShaderFiles), never with the source.
  const std::string &log() const
  {
    return m_log;
  }

  inline GLuint use() const
  {
    glUseProgram(m_shaderProgram);
    return m_shaderProgram;
  }

  void setBool(const std::string &name, bool value) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform1i(it->second, (int)value);
  }

  void setInt(const std::string &name, int value) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform1i(it->second, value);
  }

  void setFloat(const std::string &name, float value) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform1f(it->second, value);
  }

  void setVec2(const std::string &name, const glm::vec2 &value) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform2fv(it->second, 1, &value[0]);
  }

  void setVec2(const std::string &name, float x, float y) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform2f(it->second, x, y);
  }

  void setVec3(const std::string &name, const glm::vec3 &value) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform3fv(it->second, 1, &value[0]);
  }

  void setVec3(const std::string &name, float x, float y, float z) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform3f(it->second, x, y, z);
  }

  void setVec4(const std::string &name, const glm::vec4 &value) const
  {
    // --- DEBUGGING: Print address and uniform being set ---
    // std::cout << "Setting uniform on Shader Obj: " << this->getProgram() << "\tName: " << name <<
    // std::endl;
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform4fv(it->second, 1, &value[0]);
  }

  void setVec4(const std::string &name, float x, float y, float z, float w) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniform4f(it->second, x, y, z, w);
  }

  void setMat2(const std::string &name, const glm::mat2 &mat) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniformMatrix2fv(it->second, 1, GL_FALSE, &mat[0][0]);
  }

  void setMat3(const std::string &name, const glm::mat3 &mat) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniformMatrix3fv(it->second, 1, GL_FALSE, &mat[0][0]);
  }

  void setMat4(const std::string &name, const glm::mat4 &mat) const
  {
    auto it = uniforms.find(name);
    if (it != uniforms.end())
      glUniformMatrix4fv(it->second, 1, GL_FALSE, &mat[0][0]);
  }

  [[nodiscard]] inline GLuint getID() const
  {
    return m_shaderProgram;
  }
  [[nodiscard]] inline GLuint getProgram() const
  {
    return m_shaderProgram;
  }

  inline GLuint getShaderAttrLocation(const char *name) const
  {
    return glGetUniformLocation(m_shaderProgram, name);
  }

  inline GLuint getUniformLocation(const std::string &name) const
  {
    auto it = uniforms.find(name); // This map should be mutable if we want to cache on find
    if (it != uniforms.end())
    {
      return it->second;
    }
    // Return an invalid location if not found
    return -1;
  }

private:
  GLuint compileShader(GLenum type, const char *source, const char *stage);
  void cacheUniforms();

  GLuint m_shaderProgram = 0;
  std::string m_log;

  bool freeShader = true;

  std::unordered_map<std::string, GLuint> uniforms;

  std::string getFileString(const char *file_path)
  {
    std::ifstream in(file_path);
    if (!in.is_open())
    {
      std::cerr << "ERROR::SHADER::FILE_NOT_FOUND: " << file_path << std::endl;
      return "";
    }
    std::stringstream sstr;
    sstr << in.rdbuf();
    return sstr.str();
  }
};
