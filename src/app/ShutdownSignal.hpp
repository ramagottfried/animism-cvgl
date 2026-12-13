#pragma once

namespace cue_app
{
// Ctrl-C / SIGTERM. The handler only flips a flag that shutdownRequested() reports; the program's
// loop polls it, so an interrupt leaves through stop() like Cmd+Q does instead of killing the
// process mid-frame and orphaning SC voices (ARCHITECTURE.md §2a). Install before anything else is
// constructed. A second signal restores the default disposition and kills the process.
// Installed with SA_RESTART: the UDP listener's blocking recvfrom must not fail with EINTR while
// the socket is still needed for /notify 0.
void installShutdownSignals();

// True once a shutdown signal has arrived.
bool shutdownRequested();
} // namespace cue_app
