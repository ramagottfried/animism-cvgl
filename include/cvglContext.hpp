#pragma once

// Include standard headers
#include <algorithm>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#define GL_SILENCE_DEPRECATION
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>

#include "cvglFramebuffer.hpp"

#define GLM_ENABLE_EXPERIMENTAL 1
#include <glm/gtx/transform.hpp> // after <glm/glm.hpp>

// #include "opencv2/core/utility.hpp"

// What the shader specs need to know about the screen they draw into.
struct RenderContext
{
  float screenAspect = 1;  // the screen's width / height
  int screenHeight = 0;    // the screen's height in pixels
  float pictureAspect = 1; // the camera picture's aspect as placed in the screen
};

class cvglContext
{
public:
  cvglContext();
  ~cvglContext();

  // False when the window or GLAD cannot be created. visible = false opens a hidden window.
  bool setupWindow(int width, int height, std::string name = "cvgl", bool visible = true);

  void set_time_uniform(float t);
  /*
  int loadShaderFiles(const char * vertex_file_path, const char * fragment_file_path);
  int loadShaderFiles(const std::string& vertex_file_path, const std::string& fragment_file_path);

  int loadShaders(const GLchar* vertex_src, const GLchar* fragment_src);

  inline GLuint getShader(){ return m_shaderProgram; }

  inline GLuint getShaderAttrLocation(const char *name)
  {
      return glGetUniformLocation(m_shaderProgram, name );
  }

  */
  //  void genTexture();
  // void setMatTexture(cv::Mat mat);

  inline bool isActive()
  {
    return (glfwGetCurrentContext() != NULL);
  }

  inline void clearColor(float r, float b, float g, float a)
  {
    glClearColor(r, g, b, a);
  }

  inline void clear()
  {
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  }

  inline void drawAndPoll()
  {
    glfwSwapBuffers(m_window);
    glfwPollEvents();
  }

  // the glfw loop can only be on the main thread!
  inline void doPollLoop()
  {
    while (!m_should_close)
    {
      glfwPollEvents();
      m_should_close = shouldClose();
    }
  }

  inline int shouldClose()
  {
    return glfwWindowShouldClose(m_window);
  }

  void useShader()
  {
    glUseProgram(m_shaderProgram);
  }

  void printFPS()
  {
    time = glfwGetTime();
    std::cout << 1.0f / (time - prevtime) << std::endl;
    prevtime = time;
  }

  void runningAvgFPS()
  {
    time = glfwGetTime();
    double fps = 1.0f / (time - prevtime);
    accumulator = (accumulator_alpha * fps) + (1.0 - accumulator_alpha) * accumulator;
    std::cout << accumulator << std::endl;
    prevtime = time;
  }

  inline bool isClosing()
  {
    return m_should_close;
  }

  void bindDefaultFramebuffer()
  {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    glEnable(GL_BLEND);
    // --- FIX: Use standard alpha blending to match the rest of the app ---
    // This was previously set to (GL_ONE, GL_ONE_MINUS_SRC_ALPHA), which is for pre-multiplied
    // alpha.
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  }

  // The window's framebuffer in pixels; (0, 0) with no window, and while it is minimized.
  glm::ivec2 framebufferSize() const
  {
    int w = 0, h = 0;
    if (m_window)
      glfwGetFramebufferSize(m_window, &w, &h);
    return glm::ivec2(std::max(w, 0), std::max(h, 0));
  }

  void bindTextureByID(GLuint tex_id)
  {
    glBindTexture(GL_TEXTURE_2D, tex_id);
  }

  inline GLFWwindow *getWindow()
  {
    return m_window;
  }

  void enterFullScreen()
  {
    GLFWmonitor *current_monitor = glfwGetWindowMonitor(m_window);

    // null if not currently full screen
    if (current_monitor == NULL)
    {
      initMonitors();
      glfwGetWindowPos(m_window, &win_xpos, &win_ypos);
      glfwGetWindowSize(m_window, &win_w, &win_h);
    }
    else
    {
      for (int i = 0; i < monitors.size(); i++)
      {
        if (current_monitor == monitors[i])
        {
          current_monitor_index = i;
          break;
        }
      }
    }

    current_monitor_index = (current_monitor_index + 1) % monitors.size();

    const GLFWvidmode *mode = glfwGetVideoMode(monitors[current_monitor_index]);

    glfwSetWindowMonitor(m_window, monitors[current_monitor_index], 0, 0, mode->width, mode->height,
                         mode->refreshRate);
  }

  void exitFullScreen()
  {
    // if currently full screen
    if (glfwGetWindowMonitor(m_window) != NULL)
    {
      glfwSetWindowMonitor(m_window, NULL, win_xpos, win_ypos, win_w, win_h, 0);
      current_monitor_index = -1;
    }
  }

  void initMonitors()
  {
    int count = 0;
    GLFWmonitor **monitorPtrs = glfwGetMonitors(&count);
    for (int i = 0; i < count; i++)
      monitors.emplace_back(monitorPtrs[i]);
  }

private:
  GLFWwindow *m_window = nullptr;

  std::vector<GLFWmonitor *> monitors;
  int current_monitor_index = -1;

  GLuint m_shaderProgram = 0;
  GLuint m_vertexShader = 0;
  GLuint m_fragmentShader = 0;

  int win_xpos = 0;
  int win_ypos = 0;
  int win_w = 0;
  int win_h = 0;

  bool m_should_close = false;

  double time = glfwGetTime();
  double prevtime = time;
  double accumulator = 0;
  double accumulator_alpha = 0.1;
};
