#pragma once

#define GL_SILENCE_DEPRECATION
#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <stdexcept>

// The image the piece makes: a fixed-size, multisampled RGBA8 framebuffer that is resolved into a
// plain texture at the end of each render. The window shows the resolved texture.
class cvglScreen
{
public:
  // 4 samples, or as many as the GPU has below that; an ordinary renderbuffer under 2.
  cvglScreen(int width, int height) : m_width(width), m_height(height)
  {
    GLint max_samples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
    const int samples = std::min(4, (int)max_samples);

    glGenRenderbuffers(1, &m_rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, m_rbo);
    if (samples >= 2)
      glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, width, height);
    else
      glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_rbo);
    bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glGenTextures(1, &m_tex);
    glBindTexture(GL_TEXTURE_2D, m_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &m_resolve_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_resolve_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_tex, 0);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (!complete)
    {
      release();
      throw std::runtime_error("cvglScreen: framebuffer is not complete");
    }
  }

  ~cvglScreen()
  {
    release();
  }

  cvglScreen(const cvglScreen &) = delete;
  cvglScreen &operator=(const cvglScreen &) = delete;

  // The multisampled framebuffer, viewport its size.
  void bind()
  {
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glViewport(0, 0, m_width, m_height);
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

  // The multisampled image into the texture; leaves framebuffer 0 bound.
  void resolve()
  {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_resolve_fbo);
    glBlitFramebuffer(0, 0, m_width, m_height, 0, 0, m_width, m_height, GL_COLOR_BUFFER_BIT,
                      GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }

  // The resolved texture into framebuffer 0's rect (x, y, w, h in GL pixels), scaled linearly.
  void blitTo(glm::ivec4 rect)
  {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_resolve_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, m_width, m_height, rect.x, rect.y, rect.x + rect.z, rect.y + rect.w,
                      GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }

  // The resolved image into `pack_buffer` (a GL_PIXEL_PACK_BUFFER of at least 4 * width * height
  // bytes): bytes B, G, R, A, rows bottom up. Returns at once; the GPU does the copy, so the caller
  // fences it. Leaves pack buffer 0 and framebuffer 0 bound.
  void readInto(GLuint pack_buffer)
  {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_resolve_fbo);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pack_buffer);
    glReadPixels(0, 0, m_width, m_height, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }

  inline GLuint texture() const
  {
    return m_tex;
  }
  inline int width() const
  {
    return m_width;
  }
  inline int height() const
  {
    return m_height;
  }

private:
  void release()
  {
    if (m_resolve_fbo)
      glDeleteFramebuffers(1, &m_resolve_fbo);
    if (m_fbo)
      glDeleteFramebuffers(1, &m_fbo);
    if (m_tex)
      glDeleteTextures(1, &m_tex);
    if (m_rbo)
      glDeleteRenderbuffers(1, &m_rbo);
    m_resolve_fbo = m_fbo = m_tex = m_rbo = 0;
  }

  GLuint m_fbo = 0;
  GLuint m_rbo = 0;
  GLuint m_resolve_fbo = 0;
  GLuint m_tex = 0;
  int m_width;
  int m_height;
};
