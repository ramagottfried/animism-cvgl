#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <glm/glm.hpp>

#include "cvglScreen.hpp"

// Records the screen to a .mov: each frame read back through a ring of pixel-pack buffers (the
// render never waits on the GPU) and piped, as raw BGRA, to an `ffmpeg` child process that encodes
// it. Output is a fixed rate (Recording.hpp's schedule): a repeat when the render is slow, a skip
// when it is fast. Everything but request()/requested() is for the GL thread; the writer thread
// shares only one mutex with it. Spec: docs/output-plan.md, S3.
class cvglRecorder
{
public:
  struct Settings
  {
    std::string codec; // "prores" or "h264"
    int rate;          // output frames per second
    glm::ivec2 size;   // the screen's size
    std::filesystem::path folder;
  };

  // The last finished recording. frames = frames written to ffmpeg, whole writes only.
  struct Stats
  {
    std::filesystem::path path;
    long frames = 0, repeats = 0, drops = 0;
    bool ok = false;
  };

  explicit cvglRecorder(Settings settings); // prints the boot line
  ~cvglRecorder();                          // finish(); needs the GL context

  cvglRecorder(const cvglRecorder &) = delete;
  cvglRecorder &operator=(const cvglRecorder &) = delete;

  // Any thread. update() acts on it. The recorder sets it back to false itself when a start is
  // refused or a recording fails.
  void request(bool on);
  bool requested() const;

  // Once per loop. `screen` is the screen rendered this loop, or null when the window showed black.
  void update(cvglScreen *screen, double now);

  // Stops and blocks until the file is closed. Nothing when idle.
  void finish();

  // Seconds scheduled so far while recording, else nullopt.
  std::optional<double> recordedSeconds() const;
  const std::optional<Stats> &lastStats() const
  {
    return m_last;
  }

private:
  enum class State
  {
    Idle,
    Recording, // scheduling frames
    Stopping,  // not scheduling; readbacks still pending
    Finishing  // queue closed; the writer is draining and ffmpeg closing
  };

  // A readback in flight, or a black run (pbo -1).
  struct Pending
  {
    int pbo;
    GLsync fence;
    long count;
  };
  // What the writer takes: a frame buffer written `count` times.
  struct Entry
  {
    int buf;
    long count;
  };

  static constexpr int kPbos = 3;
  static constexpr int kFrameBuffers = 8;
  static constexpr size_t kQueueMax = 8;

  void start();
  void collect();
  void closeQueue();
  void finalize();
  void queueBlack(long count);
  bool queueReadback(const Pending &p);
  void dropLocked(long count);
  void writerMain();
  void closeAndReap();

  Settings m_settings;
  std::atomic<bool> m_request{false};
  State m_state = State::Idle;
  std::optional<Stats> m_last;

  // Main thread only.
  std::filesystem::path m_path;
  double m_t0 = 0.0;
  long m_scheduled = 0, m_repeats = 0, m_drops = 0;
  std::deque<Pending> m_pending;
  std::vector<GLuint> m_pbos;
  std::vector<int> m_free_pbos;
  size_t m_frame_bytes = 0;
  std::thread m_writer;
  int m_black = 0; // the black buffer's index (the last)

  // The writer's process: set at start, then the writer's own until it is joined.
  int m_fd = -1;
  int m_pid = -1;

  // Shared, under m_mutex.
  std::mutex m_mutex;
  std::condition_variable m_cv;
  std::deque<Entry> m_queue;
  std::vector<int> m_free_buffers;
  bool m_closed = false;
  std::vector<std::vector<unsigned char>> m_buffers; // each written by one thread at a time

  // The writer's result, read after m_done.
  std::atomic<bool> m_done{false};
  std::atomic<long> m_written{0};
  int m_write_errno = 0;
  int m_exit_status = 0; // waitpid's status
  bool m_killed = false;
};
