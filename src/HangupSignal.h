// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <csignal>

namespace pom2 {

/// SIGHUP (the terminal closed, the ssh session dropped) ends the program
/// the way SIGTERM does: `Stop`, the program's own handler, sets its stop
/// flag and the normal quit saves. Untaken, its default action killed the
/// process and the last writes to a disk with it (bug hunt 2026-12-23).
///
/// A hangup the parent chose to ignore stays ignored: that is how nohup
/// works, and it is what the first call asks. Nothing to do on Windows.
///
/// Once taken, SIGPIPE is ignored: the reader of our log may be gone with the
/// terminal, and a log line would then kill the save. Not before: `POM2 |
/// head` still ends on its first write to the closed pipe.
///
/// [B] POSIX.1-2017 XSH 2.4.3: signal() is async-signal-safe, so the handler
/// may call it. `Stop` may do no more than write a sig_atomic_t or a
/// lock-free atomic.
template <void (*Stop)(int)>
void stopOnHangup()
{
#ifdef SIGHUP
    struct sigaction inherited {};
    if (sigaction(SIGHUP, nullptr, &inherited) == 0 && inherited.sa_handler == SIG_IGN) return;
    std::signal(SIGHUP, [](int sig) {
        std::signal(SIGPIPE, SIG_IGN);
        Stop(sig);
    });
#endif
}

} // namespace pom2
