#pragma once

#define GL_SILENCE_DEPRECATION
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <opencv2/core.hpp>

#include <memory>
#include <stdexcept>
#include <utility>

// A float render target: one FBO with one texture, no depth (the scene is 2D, depth test off).
class cvglFramebuffer
{
public:
  // internal_format: GL_RGBA16F, GL_RGBA32F, GL_RG16F or GL_RG8.
  cvglFramebuffer(int width, int height, GLenum internal_format)
      : m_width(width), m_height(height)
  {
    glGenTextures(1, &m_tex);
    glBindTexture(GL_TEXTURE_2D, m_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, internal_format, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
    // No mipmaps, so the default minification filter would leave the texture incomplete.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_tex, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (!complete)
    {
      release();
      throw std::runtime_error("cvglFramebuffer: framebuffer is not complete");
    }
  }

  ~cvglFramebuffer()
  {
    release();
  }

  cvglFramebuffer(const cvglFramebuffer &) = delete;
  cvglFramebuffer &operator=(const cvglFramebuffer &) = delete;

  // Draw target for premultiplied content: separate blend keeps the alpha right.
  void bind()
  {
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);

    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glViewport(0, 0, m_width, m_height);

    glEnable(GL_LINE_SMOOTH);
    glHint(GL_LINE_SMOOTH_HINT, GL_NICEST);
  }

  // Binds, then clears to transparent black. The caller's clear color is left as it was.
  void clear()
  {
    bind();
    GLfloat prev[4];
    glGetFloatv(GL_COLOR_CLEAR_VALUE, prev);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT);
    glClearColor(prev[0], prev[1], prev[2], prev[3]);
  }

  inline GLuint getTexID() const
  {
    return m_tex;
  }
  inline int getWidth() const
  {
    return m_width;
  }
  inline int getHeight() const
  {
    return m_height;
  }

private:
  void release()
  {
    if (m_fbo)
      glDeleteFramebuffers(1, &m_fbo);
    if (m_tex)
      glDeleteTextures(1, &m_tex);
    m_fbo = 0;
    m_tex = 0;
  }

  GLuint m_fbo = 0;
  GLuint m_tex = 0;
  int m_width;
  int m_height;
};

// The three targets of the feedback loop, sized to the window's framebuffer. The input (L) holds
// one frame's new content (it never accumulates); fb[n] and fb[n-1] ping-pong and carry the
// trails, in 32-bit float so that v * k still fades at any brightness and decay setting.
class cvglFeedbackTargets
{
public:
  explicit cvglFeedbackTargets(GLFWwindow *window) : m_window(window)
  {
  }

  // Sizes the targets to glfwGetFramebufferSize: allocates on the first call and reallocates when
  // the size has changed. Returns true when it did, the new targets being cleared. A zero-sized
  // framebuffer (minimized) leaves them as they are.
  bool prepare()
  {
    int w = 0, h = 0;
    glfwGetFramebufferSize(m_window, &w, &h);
    if (w <= 0 || h <= 0)
      return false;
    if (m_input && m_input->getWidth() == w && m_input->getHeight() == h)
      return false;

    m_input = std::make_unique<cvglFramebuffer>(w, h, GL_RGBA16F);
    m_fb[0] = std::make_unique<cvglFramebuffer>(w, h, GL_RGBA32F);
    m_fb[1] = std::make_unique<cvglFramebuffer>(w, h, GL_RGBA32F);
    m_input->clear();
    m_fb[0]->clear();
    m_fb[1]->clear();
    return true;
  }

  // True once prepare() has allocated the targets.
  bool ready() const
  {
    return m_input != nullptr;
  }

  cvglFramebuffer &input()
  {
    return *m_input;
  }
  cvglFramebuffer &current()
  {
    return *m_fb[m_n];
  }
  cvglFramebuffer &previous()
  {
    return *m_fb[1 - m_n];
  }
  void swap()
  {
    m_n = 1 - m_n;
  }

  // The default framebuffer, with the blend and viewport the rest of the app draws with.
  void bindScreen()
  {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    int w = 0, h = 0;
    glfwGetFramebufferSize(m_window, &w, &h);
    glViewport(0, 0, w, h);
  }

private:
  GLFWwindow *m_window;
  std::unique_ptr<cvglFramebuffer> m_input;
  std::unique_ptr<cvglFramebuffer> m_fb[2];
  int m_n = 0;
};

// The targets of the flow pass, sized by the camera frame rather than the window: two luma textures
// (the last two camera frames flow saw, each with its capture time) and the field they produce.
// Allocating forgets everything, so a size change is a new object.
class cvglFlowTargets
{
public:
  struct Luma
  {
    GLuint tex = 0;
    double time = 0.0; // capture time, seconds
    bool valid = false;
    cv::Mat grey; // CPU copy of the luma, for CPU flow (DIS)
  };

  cvglFlowTargets(int width, int height)
      : m_width(width), m_height(height), m_field(width, height, GL_RG16F)
  {
    for (Luma *l : {&m_cur, &m_prev})
    {
      glGenTextures(1, &l->tex);
      glBindTexture(GL_TEXTURE_2D, l->tex);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, width, height, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    // The field is not cleared: it is read only after a flow pass has written all of it, and a
    // clear here would leave its framebuffer bound, with its viewport, ahead of the scene's render.
  }

  ~cvglFlowTargets()
  {
    glDeleteTextures(1, &m_cur.tex);
    glDeleteTextures(1, &m_prev.tex);
  }

  cvglFlowTargets(const cvglFlowTargets &) = delete;
  cvglFlowTargets &operator=(const cvglFlowTargets &) = delete;

  int width() const
  {
    return m_width;
  }
  int height() const
  {
    return m_height;
  }
  Luma &cur()
  {
    return m_cur;
  }
  Luma &prev()
  {
    return m_prev;
  }
  cvglFramebuffer &field()
  {
    return m_field;
  }

  // cur becomes prev, textures and times together; cur is then free to be overwritten.
  void swap()
  {
    std::swap(m_cur, m_prev);
  }

  void forget()
  {
    m_cur.valid = false;
    m_prev.valid = false;
  }

  // Uploads width*height 8-bit luma, tightly packed, into cur.
  void upload(const unsigned char *luma)
  {
    GLint align = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, m_cur.tex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_width, m_height, GL_RED, GL_UNSIGNED_BYTE, luma);
    glBindTexture(GL_TEXTURE_2D, 0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, align);
  }

private:
  int m_width;
  int m_height;
  Luma m_cur, m_prev;
  cvglFramebuffer m_field;
};
