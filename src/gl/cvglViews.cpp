#include "cvglViews.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>

#include "Transform2D.hpp"

#if defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#include <CoreGraphics/CoreGraphics.h>
#include <CoreVideo/CoreVideo.h>
#include <GLFW/glfw3native.h>
#include <objc/message.h>
#endif

namespace
{
constexpr auto kTickTimeout = std::chrono::milliseconds(100);

void say(const char *colour, const std::string &line)
{
  std::cout << colour << line << "\033[0m" << std::endl;
}
constexpr const char *kGreen = "\033[1;32m";
constexpr const char *kYellow = "\033[1;33m";
constexpr const char *kRed = "\033[1;31m";

void refuseClose(GLFWwindow *window)
{
  glfwSetWindowShouldClose(window, GLFW_FALSE);
}

std::string regionText(const glm::vec4 &r)
{
  std::ostringstream s;
  s << "[" << r.x << ", " << r.y << ", " << r.z << ", " << r.w << "]";
  return s.str();
}
} // namespace

#if defined(__APPLE__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif

// The count of display refreshes seen, and the display link that makes them. The count and the
// timing-out flag belong here, not to a link, so a remade link keeps the count.
struct cvglViews::Pacing
{
  std::mutex mutex;
  std::condition_variable changed;
  uint64_t ticks = 0;      // under mutex; the callback's only write
  bool timing_out = false; // main thread only: the streak of timeouts being reported
  bool fallback = false;   // main thread only: no display link, the swap paces the loop

#if defined(__APPLE__)
  CVDisplayLinkRef link = nullptr;
  CGDirectDisplayID display = 0;

  static CVReturn onTick(CVDisplayLinkRef, const CVTimeStamp *, const CVTimeStamp *, CVOptionFlags,
                         CVOptionFlags *, void *self)
  {
    auto *p = static_cast<Pacing *>(self);
    {
      std::lock_guard<std::mutex> lock(p->mutex);
      ++p->ticks;
    }
    p->changed.notify_all();
    return kCVReturnSuccess;
  }

  // Stops and releases the link; CVDisplayLinkStop is assumed not to return while the callback
  // runs.
  void stopLink()
  {
    if (!link)
      return;
    CVDisplayLinkStop(link);
    CVDisplayLinkRelease(link);
    link = nullptr;
  }

  // A started link for `id`; false (nothing kept) when it cannot be made.
  bool startLink(CGDirectDisplayID id)
  {
    CVDisplayLinkRef made = nullptr;
    if (CVDisplayLinkCreateWithCGDisplay(id, &made) != kCVReturnSuccess || !made)
      return false;
    if (CVDisplayLinkSetOutputCallback(made, &Pacing::onTick, this) != kCVReturnSuccess ||
        CVDisplayLinkStart(made) != kCVReturnSuccess)
    {
      CVDisplayLinkRelease(made);
      return false;
    }
    link = made;
    display = id;
    return true;
  }
#else
  void stopLink()
  {
  }
#endif

  // Before the mutex and the condition variable go.
  ~Pacing()
  {
    stopLink();
  }
};

cvglViews::cvglViews() : m_pacing(std::make_unique<Pacing>())
{
}

cvglViews::~cvglViews()
{
  m_pacing->stopLink();
  closeWindows();
}

#if defined(__APPLE__)
#pragma clang diagnostic pop
#endif

void cvglViews::makeCurrent(size_t i)
{
  glfwMakeContextCurrent(m_views[i].window);
}

// Each view's FBO is deleted in its own context, the windows but view 0's destroyed, and view 0's
// context left current.
void cvglViews::closeWindows()
{
  for (size_t i = 0; i < m_views.size(); ++i)
  {
    View &v = m_views[i];
    if (v.read_fbo)
    {
      makeCurrent(i);
      glDeleteFramebuffers(1, &v.read_fbo);
      v.read_fbo = 0;
    }
  }
  for (size_t i = m_views.size(); i-- > 1;)
    if (m_views[i].window)
    {
      glfwDestroyWindow(m_views[i].window);
      m_views[i].window = nullptr;
    }
  if (!m_views.empty() && m_views[0].window)
    makeCurrent(0);
}

bool cvglViews::open(cvglContext &context, glm::ivec2 screen, const std::vector<ViewConfig> &views,
                     bool visible)
{
  m_screen = screen;
  m_views.clear();
  m_windowed.assign(views.size(), Windowed());

  for (size_t i = 0; i < views.size(); ++i)
  {
    const ViewConfig &c = views[i];
    const glm::vec4 region(c.region[0], c.region[1], c.region[2], c.region[3]);
    const glm::ivec4 px = regionPixels(region, screen);
    const glm::ivec2 size = capToWorkArea(glm::ivec2(px.z, px.w));

    View v;
    v.name = c.name;
    v.region = region;
    v.flip = c.flip;
    if (i == 0)
    {
      if (!context.setupWindow(size.x, size.y, c.name, visible))
        return false;
      v.window = context.getWindow();
    }
    else
    {
      v.window = glfwCreateWindow(size.x, size.y, c.name.c_str(), nullptr, m_views[0].window);
      if (!v.window)
      {
        say(kRed, "[views] cannot open the window for \"" + c.name + "\"");
        closeWindows();
        m_views.clear();
        return false;
      }
      int x = 0, y = 0;
      glfwGetWindowPos(m_views[i - 1].window, &x, &y);
      glfwSetWindowPos(v.window, x + 40, y + 40);
      glfwSetInputMode(v.window, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
      glfwSetWindowCloseCallback(v.window, refuseClose);
    }
    if (c.paces)
      m_pacing_view = i;
    m_views.push_back(std::move(v));
  }

  for (size_t i = 0; i < m_views.size(); ++i)
  {
    makeCurrent(i);
    glfwSwapInterval(0);
  }
  makeCurrent(0);

#if !defined(__APPLE__)
  useFallbackPacing(); // the one pacing there is without a display link
#endif

  std::string line = "[views] ";
  for (size_t i = 0; i < m_views.size(); ++i)
  {
    const View &v = m_views[i];
    int w = 0, h = 0;
    glfwGetWindowSize(v.window, &w, &h);
    if (i)
      line += ", ";
    line += v.name + " " + std::to_string(w) + "x" + std::to_string(h);
    if (v.region != glm::vec4(0, 0, 1, 1))
      line += " " + regionText(v.region);
    std::string tags;
    if (i == 0)
      tags += "gui";
    if (i == m_pacing_view)
      tags += std::string(tags.empty() ? "" : ", ") + "paces";
    if (v.flip != Flip::None)
      tags += std::string(tags.empty() ? "" : ", ") + "flip " + flipName(v.flip);
    if (!tags.empty())
      line += " (" + tags + ")";
  }
  say(kGreen, line);
  return true;
}

void cvglViews::setSource(GLuint texture)
{
  for (size_t i = 0; i < m_views.size(); ++i)
  {
    View &v = m_views[i];
    makeCurrent(i);
    if (v.read_fbo)
      glDeleteFramebuffers(1, &v.read_fbo);
    glGenFramebuffers(1, &v.read_fbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, v.read_fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }
  if (!m_views.empty())
    makeCurrent(0);
}

const cvglViews::View *cvglViews::viewOf(GLFWwindow *window) const
{
  for (const View &v : m_views)
    if (v.window == window)
      return &v;
  return nullptr;
}

bool cvglViews::isGui(GLFWwindow *window) const
{
  return !m_views.empty() && m_views[0].window == window;
}

void cvglViews::drawView(size_t i, bool picture, const std::function<void()> &drawGui)
{
  View &v = m_views[i];
  makeCurrent(i);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  int fw = 0, fh = 0;
  glfwGetFramebufferSize(v.window, &fw, &fh);
  glViewport(0, 0, fw, fh);
  glClearColor(0.f, 0.f, 0.f, 0.f);
  glClear(GL_COLOR_BUFFER_BIT);

  if (picture && v.read_fbo && fw > 0 && fh > 0)
  {
    const glm::ivec4 src = regionPixels(v.region, m_screen);
    const glm::ivec4 dst = glm::ivec4(glm::round(fitRect(
        glm::vec2(float(src.z), float(src.w)), glm::vec4(0, 0, fw, fh), Fit::Fit)));
    if (dst.z > 0 && dst.w > 0)
    {
      glBindFramebuffer(GL_READ_FRAMEBUFFER, v.read_fbo);
      glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
      // The blit mirrors when source and destination run opposite ways: swap the edges to flip.
      const int dx0 = flipsX(v.flip) ? dst.x + dst.z : dst.x;
      const int dx1 = flipsX(v.flip) ? dst.x : dst.x + dst.z;
      const int dy0 = flipsY(v.flip) ? dst.y + dst.w : dst.y;
      const int dy1 = flipsY(v.flip) ? dst.y : dst.y + dst.w;
      glBlitFramebuffer(src.x, src.y, src.x + src.z, src.y + src.w, dx0, dy0, dx1, dy1,
                        GL_COLOR_BUFFER_BIT, GL_LINEAR);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
  }
  if (i == 0 && drawGui)
    drawGui();
}

void cvglViews::drawAll(bool picture, const std::function<void()> &drawGui)
{
  for (size_t i = 0; i < m_views.size(); ++i)
  {
    drawView(i, picture, drawGui);
    glFlush();
  }
  if (!m_views.empty())
    makeCurrent(0);
}

void cvglViews::swapAll()
{
  if (m_views.empty())
    return;
  makeCurrent(m_pacing_view);
  glfwSwapBuffers(m_views[m_pacing_view].window);
  for (size_t i = 0; i < m_views.size(); ++i)
  {
    if (i == m_pacing_view)
      continue;
    makeCurrent(i);
    glfwSwapBuffers(m_views[i].window);
  }
  makeCurrent(0);
}

// The pacing view's swap paces the loop: interval 1 on its context, 0 on the others.
void cvglViews::useFallbackPacing()
{
  m_pacing->fallback = true;
  for (size_t i = 0; i < m_views.size(); ++i)
  {
    makeCurrent(i);
    glfwSwapInterval(i == m_pacing_view ? 1 : 0);
  }
  makeCurrent(0);
}

#if defined(__APPLE__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

void cvglViews::waitForTick()
{
  Pacing &p = *m_pacing;
  if (p.fallback || m_views.empty())
    return;

  // Follow: the display under the pacing window's centre.
  {
    GLFWwindow *window = m_views[m_pacing_view].window;
    int x = 0, y = 0, w = 0, h = 0;
    glfwGetWindowPos(window, &x, &y);
    glfwGetWindowSize(window, &w, &h);
    CGDirectDisplayID under = 0;
    uint32_t found = 0;
    const CGPoint centre = CGPointMake(x + w * 0.5, y + h * 0.5);
    const bool onDisplay =
        CGGetDisplaysWithPoint(centre, 1, &under, &found) == kCGErrorSuccess && found > 0;
    CGDirectDisplayID want = p.link ? p.display : 0;
    if (onDisplay)
      want = under;
    else if (!p.link)
      want = CGMainDisplayID();

    if (!p.link || want != p.display)
    {
      p.stopLink();
      if (!p.startLink(want))
      {
        say(kRed, "[views] cannot make a display link for display " + std::to_string(want) +
                      ": the swap of " + m_views[m_pacing_view].name + " paces the loop");
        useFallbackPacing();
        return;
      }
      std::string name = "display " + std::to_string(want);
      int count = 0;
      GLFWmonitor **monitors = glfwGetMonitors(&count);
      for (int i = 0; i < count; ++i)
        if (glfwGetCocoaMonitor(monitors[i]) == want)
        {
          if (const char *n = glfwGetMonitorName(monitors[i]))
            name = std::string(n) + " (display " + std::to_string(want) + ")";
          break;
        }
      std::ostringstream rate;
      const CVTime period = CVDisplayLinkGetNominalOutputVideoRefreshPeriod(p.link);
      if (!(period.flags & kCVTimeIsIndefinite) && period.timeValue > 0)
        rate << std::fixed << std::setprecision(2)
             << double(period.timeScale) / double(period.timeValue) << " Hz";
      else
        rate << "rate unknown";
      say(kGreen,
          "[views] " + m_views[m_pacing_view].name + " paced by " + name + ", " + rate.str());
    }
  }

  // A tick that comes after this call starts.
  std::unique_lock<std::mutex> lock(p.mutex);
  const uint64_t seen = p.ticks;
  const bool ticked = p.changed.wait_for(lock, kTickTimeout, [&] { return p.ticks > seen; });
  lock.unlock();
  if (ticked)
    p.timing_out = false;
  else if (!p.timing_out)
  {
    p.timing_out = true;
    say(kYellow, "[views] no refresh from display " + std::to_string(p.display) +
                     " for 100 ms: presenting without waiting");
  }
}

#pragma clang diagnostic pop
#else

void cvglViews::waitForTick()
{
}

#endif

#if defined(__APPLE__)
namespace
{
// NSWindowStyleMaskFullScreen: set while the window is in (or entering) its own fullscreen.
constexpr unsigned long kStyleMaskFullScreen = 1UL << 14;

bool inNativeFullScreen(GLFWwindow *window)
{
  id ns = glfwGetCocoaWindow(window);
  const unsigned long mask =
      ((unsigned long (*)(id, SEL))objc_msgSend)(ns, sel_registerName("styleMask"));
  return (mask & kStyleMaskFullScreen) != 0;
}

void toggleNativeFullScreen(GLFWwindow *window)
{
  id ns = glfwGetCocoaWindow(window);
  ((void (*)(id, SEL, id))objc_msgSend)(ns, sel_registerName("toggleFullScreen:"), nullptr);
}
} // namespace

void cvglViews::enterFullScreen(GLFWwindow *window)
{
  if (viewOf(window) && !inNativeFullScreen(window))
    toggleNativeFullScreen(window);
}

void cvglViews::exitFullScreen(GLFWwindow *window)
{
  if (viewOf(window) && inNativeFullScreen(window))
    toggleNativeFullScreen(window);
}

#else

void cvglViews::enterFullScreen(GLFWwindow *window)
{
  const View *view = viewOf(window);
  if (!view)
    return;
  Windowed &s = m_windowed[size_t(view - m_views.data())];
  GLFWmonitor *current_monitor = glfwGetWindowMonitor(window);
  if (current_monitor == NULL)
  {
    int count = 0;
    GLFWmonitor **all = glfwGetMonitors(&count);
    s.monitors.assign(all, all + count);
    glfwGetWindowPos(window, &s.x, &s.y);
    glfwGetWindowSize(window, &s.w, &s.h);
  }
  else
  {
    for (int i = 0; i < (int)s.monitors.size(); i++)
      if (current_monitor == s.monitors[i])
      {
        s.monitor_index = i;
        break;
      }
  }
  if (s.monitors.empty())
    return;
  s.monitor_index = (s.monitor_index + 1) % (int)s.monitors.size();
  const GLFWvidmode *mode = glfwGetVideoMode(s.monitors[s.monitor_index]);
  glfwSetWindowMonitor(window, s.monitors[s.monitor_index], 0, 0, mode->width, mode->height,
                       mode->refreshRate);
}

void cvglViews::exitFullScreen(GLFWwindow *window)
{
  const View *view = viewOf(window);
  if (!view)
    return;
  Windowed &s = m_windowed[size_t(view - m_views.data())];
  if (glfwGetWindowMonitor(window) != NULL)
  {
    glfwSetWindowMonitor(window, NULL, s.x, s.y, s.w, s.h, 0);
    s.monitor_index = -1;
  }
}

#endif
