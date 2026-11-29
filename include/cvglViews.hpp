#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "AppConfig.hpp"
#include "cvglContext.hpp"

// The output windows ("views"), each showing a region of the one offscreen screen texture, and the
// loop's pacing (docs/output-plan.md, S4). View 0 is the cvglContext's own window and context:
// the scene, ImGui and the recorder live there. Every other view is a window sharing that
// context's objects, blitting the screen texture through a read FBO of its own. All of it runs on
// the main thread; the display link's callback thread touches only the tick state.
class cvglViews
{
public:
  struct View
  {
    std::string name;       // the window's title; the boot and pacing lines
    glm::vec4 region;       // screen 0-1, top-left origin, Y down
    Flip flip = Flip::None; // how this view's copy of the screen is turned
    GLFWwindow *window = nullptr;
    GLuint read_fbo = 0; // made in this view's context: the source texture as colour attachment 0
  };

  cvglViews();
  ~cvglViews();
  cvglViews(const cvglViews &) = delete;
  cvglViews &operator=(const cvglViews &) = delete;

  // Opens every view's window; view 0's through `context`. `screen` is the screen's size in
  // pixels, `views` the config's list (never empty, exactly one paces). Leaves view 0's context
  // current. False when a window cannot be made; the windows already made are destroyed.
  bool open(cvglContext &context, glm::ivec2 screen, const std::vector<ViewConfig> &views,
            bool visible = true);

  // Makes each view's read FBO, in that view's context, around `texture` (the resolved screen).
  // Once, after the screen exists. Leaves view 0's context current.
  void setSource(GLuint texture);

  const std::vector<View> &views() const
  {
    return m_views;
  }
  const View *viewOf(GLFWwindow *window) const; // nullptr for a window that is not a view's
  bool isGui(GLFWwindow *window) const;         // view 0's window

  // Every view in config order: drawView, then glFlush in that view's context. Ends with view 0's
  // context current.
  void drawAll(bool picture, const std::function<void()> &drawGui);

  // Waits for a refresh of the pacing view's display that comes after the call starts (100 ms at
  // most). With no display link it returns at once: the pacing view's swap paces the loop.
  void waitForTick();

  // glfwSwapBuffers for the pacing view, then the others in config order. Ends with view 0's
  // context current.
  void swapAll();

  // Clears view i's framebuffer to transparent black; with `picture` blits its region of the
  // source; on view 0 calls drawGui (if set). No swap; leaves view i's context current.
  void drawView(size_t i, bool picture, const std::function<void()> &drawGui);

  // Cmd+F / Cmd+W. On macOS the window's own fullscreen, the green button's: it fills the monitor
  // the window is on, keeps the display's resolution, and macOS restores the window on leaving it.
  // Elsewhere GLFW's monitor fullscreen, each enter moving to the next monitor.
  void enterFullScreen(GLFWwindow *window);
  void exitFullScreen(GLFWwindow *window);

private:
  struct Pacing; // the tick state and the display link
  struct Windowed
  {
    std::vector<GLFWmonitor *> monitors;
    int monitor_index = -1;
    int x = 0, y = 0, w = 0, h = 0; // the window, to restore on leaving
  };

  void makeCurrent(size_t i);
  void useFallbackPacing();
  void closeWindows();

  std::vector<View> m_views;
  std::vector<Windowed> m_windowed; // per view; read only where fullscreen is GLFW's
  glm::ivec2 m_screen{0, 0};
  size_t m_pacing_view = 0;
  std::unique_ptr<Pacing> m_pacing;
};
