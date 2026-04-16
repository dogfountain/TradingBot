#pragma once

#include <atomic>

namespace bot::app {

/**
 * Install SIGINT/SIGTERM handlers. On signal:
 *   - sets `should_run` to false (AS-safe atomic store),
 *   - writes one byte to a self-pipe (AS-safe) so a run loop can poll for
 *     shutdown without racing unsafe work (e.g. freeing the TUI) in the
 *     handler itself.
 *
 * The previous implementation called directly into TUI code from the
 * handler, which is undefined behaviour for anything non-async-signal-safe.
 * `run_tui` now cooperates by polling `should_run`.
 */
void install_shutdown_handlers(std::atomic<bool>& should_run);

/** File descriptor to read from for shutdown notifications, or -1. */
int shutdown_pipe_read_fd();

}  // namespace bot::app
