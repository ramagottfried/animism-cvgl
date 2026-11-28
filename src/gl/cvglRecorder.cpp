#include "cvglRecorder.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#include <sstream>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <spawn.h>
extern char **environ;
#endif

#include "Recording.hpp"

namespace
{
constexpr const char *kGreen = "\033[1;32m";
constexpr const char *kRed = "\033[1;31m";
constexpr const char *kReset = "\033[0m";

// The first PATH entry holding an executable ffmpeg; empty when none.
std::string findFfmpeg()
{
  const char *env = std::getenv("PATH");
  if (!env)
    return "";
  std::stringstream ss(env);
  std::string dir;
  while (std::getline(ss, dir, ':'))
  {
    if (dir.empty())
      continue;
    const std::string candidate = dir + "/ffmpeg";
    if (access(candidate.c_str(), X_OK) == 0)
      return candidate;
  }
  return "";
}
} // namespace

cvglRecorder::cvglRecorder(Settings settings) : m_settings(std::move(settings))
{
  const std::string ffmpeg = findFfmpeg();
  if (ffmpeg.empty())
    std::cout << kRed << "[record] ffmpeg not found on PATH: /anim/record will refuse to start"
              << kReset << std::endl;
  else
    std::cout << kGreen << "[record] " << m_settings.codec << " at " << m_settings.rate
              << " fps into " << m_settings.folder.string() << " (ffmpeg: " << ffmpeg << ")"
              << kReset << std::endl;
}

cvglRecorder::~cvglRecorder()
{
  finish();
}

void cvglRecorder::request(bool on)
{
  m_request.store(on);
}

bool cvglRecorder::requested() const
{
  return m_request.load();
}

std::optional<double> cvglRecorder::recordedSeconds() const
{
  if (m_state != State::Recording)
    return std::nullopt;
  return double(m_scheduled) / m_settings.rate;
}

// Adds to the newest queued entry (the one being written is not in the queue) and counts drops.
void cvglRecorder::dropLocked(long count)
{
  if (!m_queue.empty())
    m_queue.back().count += count;
  m_drops += count;
}

void cvglRecorder::queueBlack(long count)
{
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_queue.size() >= kQueueMax)
  {
    dropLocked(count);
    return;
  }
  m_queue.push_back({m_black, count});
  m_cv.notify_one();
}

// Copies a signalled readback into a frame buffer and queues it; false when it was dropped.
bool cvglRecorder::queueReadback(const Pending &p)
{
  int buf = -1;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_queue.size() >= kQueueMax || m_free_buffers.empty())
    {
      dropLocked(p.count);
      return false;
    }
    buf = m_free_buffers.back();
    m_free_buffers.pop_back();
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbos[p.pbo]);
  const void *src = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, m_frame_bytes, GL_MAP_READ_BIT);
  if (src)
    std::memcpy(m_buffers[buf].data(), src, m_frame_bytes);
  glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  std::lock_guard<std::mutex> lock(m_mutex);
  if (!src)
  {
    m_free_buffers.push_back(buf);
    dropLocked(p.count);
    return false;
  }
  m_queue.push_back({buf, p.count});
  m_cv.notify_one();
  return true;
}

// Takes the pending entries, oldest first, while the oldest is ready.
void cvglRecorder::collect()
{
  while (!m_pending.empty())
  {
    Pending &p = m_pending.front();
    if (p.pbo < 0)
      queueBlack(p.count);
    else
    {
      const GLenum r = glClientWaitSync(p.fence, 0, 0);
      if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED)
        return;
      queueReadback(p);
      glDeleteSync(p.fence);
      m_free_pbos.push_back(p.pbo);
    }
    m_pending.pop_front();
  }
}

void cvglRecorder::closeQueue()
{
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_closed = true;
  }
  m_cv.notify_all();
  m_state = State::Finishing;
}

void cvglRecorder::update(cvglScreen *screen, double now)
{
  if (m_state != State::Idle)
  {
    collect();
    if (m_done.load())
      finalize();
  }

  const bool wanted = m_request.load();
  if (m_state == State::Idle && wanted)
  {
    start();
    if (m_state == State::Recording)
      m_t0 = now;
  }
  else if (m_state == State::Recording && !wanted)
    m_state = State::Stopping;

  if (m_state == State::Stopping && m_pending.empty())
    closeQueue();

  if (m_state != State::Recording)
    return;

  const long n = recordFramesDue(now, m_t0, m_settings.rate) - m_scheduled;
  if (n <= 0)
    return;
  m_scheduled += n;
  m_repeats += n - 1;
  if (!screen)
  {
    if (!m_pending.empty() && m_pending.back().pbo < 0)
      m_pending.back().count += n;
    else
      m_pending.push_back({-1, nullptr, n});
    return;
  }
  if (m_free_pbos.empty())
  {
    // Three in flight: a repeat of the newest one in line.
    m_pending.back().count += n;
    m_drops += n;
    return;
  }
  const int pbo = m_free_pbos.back();
  m_free_pbos.pop_back();
  screen->readInto(m_pbos[pbo]);
  m_pending.push_back({pbo, glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), n});
}

void cvglRecorder::start()
{
  auto refuse = [this](const std::string &why)
  {
    std::cout << kRed << "[record] " << why << kReset << std::endl;
    m_request.store(false);
  };
#ifndef __APPLE__
  refuse("recording needs macOS (VideoToolbox)");
  return;
#else
  const std::string ffmpeg = findFfmpeg();
  if (ffmpeg.empty())
    return refuse("ffmpeg not found on PATH");
  const std::string size_error =
      recordSizeError(m_settings.codec, m_settings.size.x, m_settings.size.y);
  if (!size_error.empty())
    return refuse(size_error);
  std::error_code ec;
  std::filesystem::create_directories(m_settings.folder, ec);
  if (ec)
    return refuse("cannot create " + m_settings.folder.string() + ": " + ec.message());

  const std::filesystem::path path = recordingPath(m_settings.folder, std::time(nullptr));
  std::vector<std::string> args = recordFfmpegArgs(
      m_settings.codec, m_settings.size.x, m_settings.size.y, m_settings.rate, path.string());
  std::vector<char *> argv;
  argv.push_back(const_cast<char *>(ffmpeg.c_str()));
  for (std::string &a : args)
    argv.push_back(a.data());
  argv.push_back(nullptr);

  int fds[2];
  if (pipe(fds) != 0)
    return refuse(std::string("pipe failed: ") + std::strerror(errno));
  fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  fcntl(fds[1], F_SETFD, FD_CLOEXEC);
  fcntl(fds[1], F_SETNOSIGPIPE, 1);

  posix_spawn_file_actions_t actions;
  posix_spawnattr_t attr;
  posix_spawn_file_actions_init(&actions);
  posix_spawnattr_init(&attr);
  posix_spawn_file_actions_adddup2(&actions, fds[0], 0);
  posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addinherit_np(&actions, 2);
  // Nothing else of ours leaks into ffmpeg; its own process group, so a Ctrl-C reaches only the
  // app, whose shutdown closes the file with every frame in it.
  posix_spawnattr_setpgroup(&attr, 0);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETPGROUP);
  pid_t pid = 0;
  const int rc = posix_spawn(&pid, ffmpeg.c_str(), &actions, &attr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attr);
  close(fds[0]);
  if (rc != 0)
  {
    close(fds[1]);
    return refuse(std::string("cannot start ffmpeg: ") + std::strerror(rc));
  }

  m_path = path;
  m_fd = fds[1];
  m_pid = pid;
  m_frame_bytes = size_t(4) * m_settings.size.x * m_settings.size.y;
  m_buffers.assign(kFrameBuffers + 1, std::vector<unsigned char>());
  for (int i = 0; i < kFrameBuffers; ++i)
    m_buffers[i].resize(m_frame_bytes);
  m_black = kFrameBuffers;
  m_buffers[m_black].assign(m_frame_bytes, 0);
  m_free_buffers.clear();
  for (int i = 0; i < kFrameBuffers; ++i)
    m_free_buffers.push_back(i);
  m_queue.clear();
  m_closed = false;
  m_done = false;
  m_written = 0;
  m_write_errno = 0;
  m_exit_status = 0;
  m_killed = false;
  m_scheduled = m_repeats = m_drops = 0;
  m_pending.clear();

  m_pbos.assign(kPbos, 0);
  glGenBuffers(kPbos, m_pbos.data());
  m_free_pbos.clear();
  for (int i = 0; i < kPbos; ++i)
  {
    glBindBuffer(GL_PIXEL_PACK_BUFFER, m_pbos[i]);
    glBufferData(GL_PIXEL_PACK_BUFFER, m_frame_bytes, nullptr, GL_STREAM_READ);
    m_free_pbos.push_back(i);
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

  m_writer = std::thread([this] { writerMain(); });
  m_state = State::Recording;
  std::cout << kGreen << "[record] " << m_settings.size.x << "x" << m_settings.size.y << " "
            << m_settings.codec << " at " << m_settings.rate << " fps -> " << m_path.string()
            << kReset << std::endl;
#endif
}

void cvglRecorder::writerMain()
{
  const size_t bytes = m_frame_bytes;
  for (;;)
  {
    Entry e;
    {
      std::unique_lock<std::mutex> lock(m_mutex);
      m_cv.wait(lock, [this] { return !m_queue.empty() || m_closed; });
      if (m_queue.empty())
        break;
      e = m_queue.front();
      m_queue.pop_front();
    }
    const unsigned char *data = m_buffers[e.buf].data();
    bool failed = false;
    for (long i = 0; i < e.count && !failed; ++i)
    {
      size_t off = 0;
      while (off < bytes)
      {
        const ssize_t w = write(m_fd, data + off, bytes - off);
        if (w < 0)
        {
          if (errno == EINTR)
            continue;
          m_write_errno = errno;
          failed = true;
          break;
        }
        off += size_t(w);
      }
      if (!failed)
        m_written.fetch_add(1);
    }
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      if (e.buf != m_black)
        m_free_buffers.push_back(e.buf);
      if (failed)
      {
        m_queue.clear();
        break;
      }
    }
  }
  closeAndReap();
  m_done = true;
}

// Closes ffmpeg's input and waits up to 5 s for it, then kills it.
void cvglRecorder::closeAndReap()
{
  close(m_fd);
  m_fd = -1;
  int status = 0;
  for (int i = 0; i < 500; ++i)
  {
    const pid_t r = waitpid(m_pid, &status, WNOHANG);
    if (r == m_pid)
    {
      m_exit_status = status;
      return;
    }
    if (r < 0 && errno != EINTR)
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  m_killed = true;
  kill(m_pid, SIGKILL);
  while (waitpid(m_pid, &status, 0) < 0 && errno == EINTR)
  {
  }
  m_exit_status = status;
}

// The writer is done: join it, print the stop line, free everything, go idle.
void cvglRecorder::finalize()
{
  m_writer.join();
  for (const Pending &p : m_pending)
    if (p.fence)
      glDeleteSync(p.fence);
  m_pending.clear();
  if (!m_pbos.empty())
    glDeleteBuffers(int(m_pbos.size()), m_pbos.data());
  m_pbos.clear();
  m_free_pbos.clear();
  m_buffers.clear();
  m_free_buffers.clear();
  m_queue.clear();

  Stats s;
  s.path = m_path;
  s.frames = m_written.load();
  s.repeats = m_repeats;
  s.drops = m_drops;
  std::string cause;
  if (m_write_errno != 0)
    cause = std::string("writing to ffmpeg failed: ") + std::strerror(m_write_errno);
  else if (m_killed)
    cause = "ffmpeg did not finish in 5 s and was killed";
  else if (WIFEXITED(m_exit_status) && WEXITSTATUS(m_exit_status) != 0)
    cause = "ffmpeg exited with status " + std::to_string(WEXITSTATUS(m_exit_status));
  else if (WIFSIGNALED(m_exit_status))
    cause = "ffmpeg ended on signal " + std::to_string(WTERMSIG(m_exit_status));
  s.ok = cause.empty();

  char secs[32];
  std::snprintf(secs, sizeof secs, "%.1f", double(s.frames) / m_settings.rate);
  std::ostringstream line;
  line << "[record] " << s.path.string() << ": " << s.frames << " frames, " << secs << " s at "
       << m_settings.rate << " fps; " << s.repeats << " repeated (render slower than "
       << m_settings.rate << "), " << s.drops << " dropped (recorder behind)";
  if (!s.ok)
    line << "; " << cause << "; the file is readable to its last whole second";
  std::cout << (s.ok ? kGreen : kRed) << line.str() << kReset << std::endl;

  if (!s.ok)
    m_request.store(false);
  m_last = s;
  m_state = State::Idle;
}

void cvglRecorder::finish()
{
  if (m_state == State::Idle)
    return;
  m_request.store(false);
  if (m_state == State::Recording)
    m_state = State::Stopping;
  if (m_state == State::Stopping)
  {
    // Wait for each pending readback; one still not signalled after 1 s is dropped.
    while (!m_pending.empty())
    {
      Pending &p = m_pending.front();
      if (p.pbo < 0)
        queueBlack(p.count);
      else
      {
        const GLenum r = glClientWaitSync(p.fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        if (r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED)
          queueReadback(p);
        else
        {
          std::lock_guard<std::mutex> lock(m_mutex);
          dropLocked(p.count);
        }
        glDeleteSync(p.fence);
        m_free_pbos.push_back(p.pbo);
      }
      m_pending.pop_front();
    }
    closeQueue();
  }
  finalize();
}
