
#include "cvglShader.hpp"

#include <algorithm>
#include <vector>

using namespace std;

cvglShader::cvglShader(const std::string &vertex_file_path, const std::string &fragment_file_path)
    : cvglShader(vertex_file_path, fragment_file_path, "")
{
}

cvglShader::cvglShader(const std::string &vertex_file_path, const std::string &fragment_file_path,
                       const std::string &geometry_file_path)
{
  loadShaderFiles(vertex_file_path, fragment_file_path, geometry_file_path);
}

cvglShader::cvglShader(const std::string &vSrc, const std::string &fSrc, bool isSource)
{
  (void)isSource; // unused, just for overload resolution
  loadShaders(vSrc.c_str(), fSrc.c_str());
}

cvglShader::cvglShader(const std::string &vSrc, const std::string &fSrc, const std::string &gSrc,
                       bool isSource)
{
  (void)isSource;
  loadShaders(vSrc.c_str(), fSrc.c_str(), gSrc.c_str());
}

cvglShader::cvglShader(cvglShader &&other) noexcept
    : m_shaderProgram(other.m_shaderProgram), m_log(std::move(other.m_log)),
      freeShader(other.freeShader), uniforms(std::move(other.uniforms))
{
  // Leave the moved-from object in a valid but inert state
  other.m_shaderProgram = 0;
  other.freeShader = false;
}

cvglShader &cvglShader::operator=(cvglShader &&other) noexcept
{
  if (this != &other)
  {
    // Release our own resource if we have one
    if (m_shaderProgram && freeShader)
    {
      glDeleteProgram(m_shaderProgram);
    }

    // Pilfer the resources from the other object
    m_shaderProgram = other.m_shaderProgram;
    m_log = std::move(other.m_log);
    freeShader = other.freeShader;
    uniforms = std::move(other.uniforms);

    // Leave the moved-from object in a valid but inert state
    other.m_shaderProgram = 0;
    other.freeShader = false;
  }
  return *this;
}

int cvglShader::loadShaderFiles(const std::string &vertex_file_path,
                                const std::string &fragment_file_path,
                                const std::string &geometry_file_path)
{
  string vertex_src = getFileString(vertex_file_path.c_str());
  string fragment_src = getFileString(fragment_file_path.c_str());

  if (vertex_src.empty() || fragment_src.empty())
    return 0; // getFileString will have already printed an error

  // Only read geometry file if the path is not empty
  string geometry_src;
  if (!geometry_file_path.empty())
  {
    geometry_src = getFileString(geometry_file_path.c_str());
    // It's okay if geometry_src is empty here, it means the file didn't exist, which is valid.
  }

  // Pass nullptr if the geometry source is empty. This is key.
  loadShaders(vertex_src.c_str(), fragment_src.c_str(),
              geometry_src.empty() ? nullptr : geometry_src.c_str());
  if (m_shaderProgram == 0)
  {
    std::cerr << "[cvglShader] " << vertex_file_path << ", " << fragment_file_path
              << " failed to compile" << std::endl;
    std::istringstream lines(m_log);
    for (std::string line; std::getline(lines, line);)
      std::cerr << "  " << line << std::endl;
  }
  return m_shaderProgram != 0;
}

namespace
{
// The info log with each non-empty line headed by the stage, so a multi-line log stays readable
// when printed under the line naming the file.
std::string tagLines(const char *stage, const std::string &text)
{
  std::string out;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);)
    if (line.find_first_not_of(" \t\r") != std::string::npos)
      out += std::string(stage) + ": " + line + "\n";
  return out;
}
} // namespace

GLuint cvglShader::compileShader(GLenum type, const char *source, const char *stage)
{
  GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, NULL);
  glCompileShader(shader);

  GLint success = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
  if (!success)
  {
    // Sized by the driver: a fixed buffer cut a long log short.
    GLint length = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    std::vector<GLchar> log(std::max<GLint>(length, 1), '\0');
    glGetShaderInfoLog(shader, GLsizei(log.size()), nullptr, log.data());
    m_log = tagLines(stage, log.data());
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

string getGLUniformTypeName(GLenum type)
{
  switch (type)
  {
  case GL_FLOAT:
    return "GL_FLOAT";
  case GL_FLOAT_VEC2:
    return "GL_FLOAT_VEC2";
  case GL_FLOAT_VEC3:
    return "GL_FLOAT_VEC3";
  case GL_FLOAT_VEC4:
    return "GL_FLOAT_VEC4";
  case GL_INT:
    return "GL_INT";
  case GL_INT_VEC2:
    return "GL_INT_VEC2";
  case GL_INT_VEC3:
    return "GL_INT_VEC3";
  case GL_INT_VEC4:
    return "GL_INT_VEC4";
  case GL_BOOL:
    return "GL_BOOL";
  case GL_BOOL_VEC2:
    return "GL_BOOL_VEC2";
  case GL_BOOL_VEC3:
    return "GL_BOOL_VEC3";
  case GL_BOOL_VEC4:
    return "GL_BOOL_VEC4";
  case GL_FLOAT_MAT2:
    return "GL_FLOAT_MAT2";
  case GL_FLOAT_MAT3:
    return "GL_FLOAT_MAT3";
  case GL_FLOAT_MAT4:
    return "GL_FLOAT_MAT4";
  case GL_SAMPLER_2D:
    return "GL_SAMPLER_2D";
  case GL_SAMPLER_CUBE:
    return "GL_SAMPLER_CUBE";
  default:
    return std::to_string(type);
  }
}

int cvglShader::loadShaders(const char *vertex_src, const char *fragment_src)
{
  return loadShaders(vertex_src, fragment_src, nullptr);
}

int cvglShader::loadShaders(const char *vertex_src, const char *fragment_src,
                            const char *geometry_src)
{
  m_log.clear();
  GLuint vertexShader = compileShader(GL_VERTEX_SHADER, vertex_src, "vertex");
  if (vertexShader == 0)
    return 0;

  GLuint fragmentShader = compileShader(GL_FRAGMENT_SHADER, fragment_src, "fragment");
  if (fragmentShader == 0)
  {
    glDeleteShader(vertexShader);
    return 0;
  }

  GLuint geometryShader = 0;
  if (geometry_src != nullptr)
  {
    geometryShader = compileShader(GL_GEOMETRY_SHADER, geometry_src, "geometry");
    if (geometryShader == 0)
    {
      glDeleteShader(vertexShader);
      glDeleteShader(fragmentShader);
      return 0;
    }
  }

  // Link the shaders into a shader program
  m_shaderProgram = glCreateProgram();
  glAttachShader(m_shaderProgram, vertexShader);
  glAttachShader(m_shaderProgram, fragmentShader);
  if (geometryShader != 0)
  {
    glAttachShader(m_shaderProgram, geometryShader);
  }
  glLinkProgram(m_shaderProgram);

  // Check for linking errors
  GLint success = 0;
  glGetProgramiv(m_shaderProgram, GL_LINK_STATUS, &success);
  if (!success)
  {
    GLint length = 0;
    glGetProgramiv(m_shaderProgram, GL_INFO_LOG_LENGTH, &length);
    std::vector<GLchar> log(std::max<GLint>(length, 1), '\0');
    glGetProgramInfoLog(m_shaderProgram, GLsizei(log.size()), nullptr, log.data());
    m_log = tagLines("link", log.data());
    // It's good practice to clean up even on failure
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);
    if (geometryShader != 0)
      glDeleteShader(geometryShader);
    // A failed program must not read as a valid one: callers test getProgram() == 0.
    glDeleteProgram(m_shaderProgram);
    m_shaderProgram = 0;
    return 0;
  }

  // Once linked, the individual shader objects are no longer needed
  glDeleteShader(vertexShader);
  glDeleteShader(fragmentShader);
  if (geometryShader != 0)
  {
    glDeleteShader(geometryShader);
  }

  // After a successful link, cache all the uniform locations.
  cacheUniforms();

  return 1;
}

void cvglShader::cacheUniforms()
{
  uniforms.clear();
  GLint count;
  glGetProgramiv(m_shaderProgram, GL_ACTIVE_UNIFORMS, &count);

  // Sized by the program: a fixed buffer truncates a long name, which is then never found.
  GLint maxLength = 0;
  glGetProgramiv(m_shaderProgram, GL_ACTIVE_UNIFORM_MAX_LENGTH, &maxLength);
  std::vector<GLchar> buffer(std::max<GLint>(maxLength, 1));
  GLint size;
  GLenum type;

  for (GLint i = 0; i < count; i++)
  {
    GLsizei length = 0;
    glGetActiveUniform(m_shaderProgram, (GLuint)i, GLsizei(buffer.size()), &length, &size, &type,
                       buffer.data());
    const std::string name(buffer.data(), size_t(length));
    GLuint location = glGetUniformLocation(m_shaderProgram, name.c_str());
    uniforms[name] = location;
  }
}
