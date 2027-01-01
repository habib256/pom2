// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// ChildProcess — launch and supervise one helper program, POSIX and Win32
// behind one API.
//
// POM2 owns the child for its whole life and reaps it on shutdown. Nothing
// survives POM2 exiting: a helper left running would hold the loopback port
// the next session wants to listen on. Nothing is inherited beyond stdio, and
// that is enforced: Win32 passes bInheritHandles=FALSE, and the POSIX child
// closes every descriptor above 2 between fork() and execv() — POM2 opens no
// socket with SOCK_CLOEXEC, so without that loop the helper would inherit
// POM2's own listeners and keep them BOUND.
//
// Written for the FujiNet helper (a FujiNet desktop build POM2 can start for
// the user), but nothing here is FujiNet-specific.
//
// Two traps:
//   1. ZOMBIES. `isRunning()` does a `waitpid(WNOHANG)`, not a bare
//      `kill(pid, 0)`, which reports a dead-but-unreaped child as alive forever.
//   2. TERMINATE IS NOT A REQUEST. `stop()` asks politely, waits a grace
//      period (a FujiNet may be flushing its SD card image), and only then
//      kills. POSIX: SIGTERM to the process group. Win32: FujiNet-PC documents
//      Ctrl+C as its shutdown path, so the child tree gets a dedicated hidden
//      console; `stop()` starts a tiny broker that attaches to it and sends
//      CTRL_C_EVENT without disturbing POM2's own console, then terminates the
//      Job Object if the helper has not left within the grace period.
//
// Not available under Emscripten (no processes in a browser) nor on tvOS:
// POM2_HAS_CHILD_PROCESS is 0 there and `start()` fails cleanly.

#ifndef POM2_CHILD_PROCESS_H
#define POM2_CHILD_PROCESS_H

#include <string>
#include <vector>

#if defined(__APPLE__)
#  include <TargetConditionals.h>
#endif
// tvOS and watchOS have no fork/execve: the libretro core built for an Apple
// TV starts no helper process, and start() fails cleanly as in a browser.
#if defined(__EMSCRIPTEN__) || (defined(TARGET_OS_TV) && TARGET_OS_TV) || \
    (defined(TARGET_OS_WATCH) && TARGET_OS_WATCH)
#  define POM2_HAS_CHILD_PROCESS 0
#else
#  define POM2_HAS_CHILD_PROCESS 1
#endif

namespace pom2 {

class ChildProcess
{
public:
    ChildProcess() = default;
    ~ChildProcess();

    ChildProcess(const ChildProcess&)            = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    /// Launch `exePath` with `args` (argv[0] is supplied automatically).
    /// Relative executable paths refer to POM2's current directory.
    /// `workingDir` empty = inherit POM2's. Returns false with a
    /// human-readable reason in `errOut`; a process already running is
    /// stopped first.
    bool start(const std::string& exePath,
               const std::vector<std::string>& args,
               const std::string& workingDir,
               std::string& errOut);

    /// Alive? Reaps the child if it has exited, so this is also what keeps
    /// zombies out of the process table — call it periodically.
    bool isRunning();

    /// Ask for a clean exit (SIGTERM on POSIX, Ctrl+C on Win32), wait
    /// `graceMs`, then kill the process tree. Safe when nothing is running.
    void stop(int graceMs = 2000);

    /// The same shutdown, without waiting for it: for a destructor.
    /// `~FujiNetCard` runs inside `SlotBus::plug()`, under the emulator's
    /// state mutex on every slot rebuild and profile switch, where `stop()`'s
    /// grace period would freeze the machine and the window.
    ///
    /// Asks politely RIGHT NOW, from the caller's thread, then hands the grace
    /// period, the kill and the reap to a detached guarded thread. Ownership
    /// of the child moves with it: this object holds nothing any more, and
    /// `lastExitCode()` is -1 because nobody stayed to collect it.
    void stopDetached();

    /// Wait for every `stopDetached()` teardown still in flight, process-wide.
    /// Call it ONCE from main(), on the way out, after the last card is
    /// destroyed: a detached teardown thread dies with the process, and a
    /// helper that TRAPS SIGTERM (a wrapper script's grandchild) would survive
    /// POM2 and keep the loopback port.
    ///
    /// It raises a process-wide "we are exiting" flag, so the workers escalate
    /// to SIGKILL within one 25 ms step instead of the full 2 s grace, then
    /// waits up to `maxWaitMs` for them to finish reaping. Returns immediately
    /// when nothing is running; the flag is lowered again on return, so a
    /// long-lived process that calls it early keeps the polite behaviour.
    static void drainDetached(int maxWaitMs = 1500);

    /// Exit status of the last child that finished, or -1 if it was killed /
    /// never ran. Only meaningful once `isRunning()` has returned false.
    int  lastExitCode() const { return exitCode_; }

    /// Look for `name` on PATH and in the usual install locations: the first
    /// hit, or "".
    static std::string findOnPath(const std::string& name);

    /// Win32 implementation detail: if argv describes the short-lived
    /// console-signal broker, deliver Ctrl+C and return its exit status.
    /// Returns -1 for an ordinary invocation (and on non-Windows builds).
    /// POM2 and the supervision test call this before normal argument setup.
    static int runConsoleSignalBrokerIfRequested(int argc, char* argv[]);

private:
    void reset();

#if POM2_HAS_CHILD_PROCESS
#  ifdef _WIN32
    void* handle_ = nullptr;      ///< HANDLE, kept void* to keep windows.h out
    void* job_    = nullptr;      ///< Job Object kills the whole helper tree
#  else
    int   pid_ = -1;
#  endif
#endif
    int         exitCode_ = -1;
};

} // namespace pom2

#if POM2_HAS_CHILD_PROCESS && !defined(_WIN32)
namespace pom2 {
/// The environment a program of the HOST starts with (the browser, the file
/// picker): POM2's own, less what the AppImage put in it. LD_LIBRARY_PATH
/// names the bundle's libraries first, which the host's GTK or gio must not
/// load; AppRun keeps the caller's value for this.
std::vector<std::string> hostProgramEnvironment();
}
#endif

#endif // POM2_CHILD_PROCESS_H
