#include "app/ShutdownSignal.hpp"

#include <atomic>
#include <csignal>
#include <cstring>
#include <unistd.h>

namespace cue_app
{
namespace
{
std::atomic<bool> s_shutdown_requested{false};

// Everything here has to be async-signal-safe: set a lock-free atomic, write a
// fixed string with write(2), nothing else. std::cout, or freeing SC nodes from
// the handler, can deadlock against whatever the main thread was holding when
// the signal arrived -- which is exactly the mess the graceful path avoids.
void handleShutdownSignal(int sig)
{
  if (s_shutdown_requested.load(std::memory_order_relaxed))
  {
    // Second Ctrl-C: the graceful path is wedged (a camera thread that will not
    // join, say). Restore the default disposition and let the signal kill us.
    std::signal(sig, SIG_DFL);
    std::raise(sig);
    return;
  }
  s_shutdown_requested.store(true, std::memory_order_relaxed);

  static const char msg[] = "\n[cvgl] interrupt -- shutting down (Ctrl-C again to force quit)\n";
  ssize_t ignored = ::write(STDERR_FILENO, msg, sizeof(msg) - 1);
  (void)ignored;
}
} // namespace

void installShutdownSignals(RestartCalls restart)
{
  struct sigaction sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.sa_handler = handleShutdownSignal;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = (restart == RestartCalls::Yes) ? SA_RESTART : 0;

  sigaction(SIGINT, &sa, nullptr);
  sigaction(SIGTERM, &sa, nullptr);
}

bool shutdownRequested()
{
  return s_shutdown_requested.load(std::memory_order_relaxed);
}
} // namespace cue_app
