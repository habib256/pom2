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

// ChildProcess implementation. See the header for the zombie and
// terminate-is-not-a-request traps.

#include "ChildProcess.h"
#include "Utf8Path.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <mutex>
#include <thread>

#if POM2_HAS_CHILD_PROCESS
#  ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#      define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#      define NOMINMAX
#    endif
#    include <windows.h>
#  else
#    include <cerrno>
#    include <csignal>
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <sys/syscall.h>
#    include <sys/types.h>
#    include <sys/wait.h>
#    include <unistd.h>
#    if defined(__APPLE__)
#      include <crt_externs.h>   // _NSGetEnviron(): `environ` is not linkable
#    endif                       //   from a macOS shared image
#  endif
#endif

#if POM2_HAS_CHILD_PROCESS && !defined(_WIN32) && !defined(__APPLE__)
// POSIX puts `environ` in the program's namespace but does not promise a
// declaration in any header (glibc only exposes it under _GNU_SOURCE).
// Declaring it here is the portable spelling; a redeclaration is harmless.
extern "C" char** environ;
#endif

namespace pom2 {
namespace {

/// Process-wide bookkeeping for the teardown threads `stopDetached()` spawns.
/// They are detached — nobody can join them — so the only way main() can know
/// they finished their SIGKILL sweep is to count them. `draining` is the
/// "the process is going away, stop waiting politely" flag they poll instead
/// of sleeping through the grace period.
struct DetachedTeardowns {
    std::mutex              mtx;
    std::condition_variable cv;
    int                     pending  = 0;
    bool                    draining = false;
};

DetachedTeardowns& detachedTeardowns()
{
    // IMMORTAL, deliberately leaked. The teardown threads are DETACHED: they
    // outlive every scope that could join them, and at least one of them can
    // still be inside `graceStep()` when static destructors run. A plain
    // function-local static registers a destructor with atexit, and a
    // survivor then locks a destroyed mutex and waits on a destroyed
    // condition variable — undefined behaviour on the exit path, where a
    // crash looks like "POM2 crashed on quit" and reproduces once a month.
    // One struct's worth of memory, released by the OS. Same shape as
    // Logger's singleton.
    static DetachedTeardowns& state = *new DetachedTeardowns();
    return state;
}

/// One in-flight teardown. CONSTRUCTED ON THE CALLER'S THREAD (as a lambda
/// capture initialiser, evaluated before std::thread starts running the body)
/// so a drainDetached() racing the spawn still sees the teardown it must wait
/// for; retired by the worker when the lambda is destroyed.
class DetachedTicket
{
public:
    DetachedTicket()
    {
        auto& d = detachedTeardowns();
        std::lock_guard<std::mutex> lk(d.mtx);
        ++d.pending;
    }
    DetachedTicket(DetachedTicket&& other) noexcept : live_(other.live_)
    {
        other.live_ = false;
    }
    DetachedTicket(const DetachedTicket&)            = delete;
    DetachedTicket& operator=(const DetachedTicket&) = delete;
    ~DetachedTicket()
    {
        if (!live_) return;
        auto& d = detachedTeardowns();
        {
            std::lock_guard<std::mutex> lk(d.mtx);
            --d.pending;
        }
        d.cv.notify_all();
    }

    /// The grace-period sleep, interruptible. Returns false as soon as
    /// drainDetached() says the process is exiting, so the caller skips
    /// straight to the kill.
    static bool graceStep(int ms)
    {
        auto& d = detachedTeardowns();
        std::unique_lock<std::mutex> lk(d.mtx);
        d.cv.wait_for(lk, std::chrono::milliseconds(ms),
                      [&d] { return d.draining; });
        return !d.draining;
    }

private:
    bool live_ = true;
};

} // namespace

// Platform-independent: the registry above is the only state it touches, and
// a build with no child processes simply never registers anything.
void ChildProcess::drainDetached(int maxWaitMs)
{
    auto& d = detachedTeardowns();
    std::unique_lock<std::mutex> lk(d.mtx);
    if (d.pending == 0) return;

    d.draining = true;
    d.cv.notify_all();
    if (maxWaitMs < 0) maxWaitMs = 0;
    d.cv.wait_for(lk, std::chrono::milliseconds(maxWaitMs),
                  [&d] { return d.pending == 0; });
    // Lowered again on the way out — but ONLY when everybody finished. A
    // caller that drains early (a test, or a future "close all helpers"
    // button) must not turn every LATER stopDetached() into an instant kill.
    // On a TIMEOUT the flag stays LATCHED: the survivors are, by definition,
    // threads we gave up waiting for, and lowering the flag would put them
    // back to sleep for the rest of their 2 s grace — sleeping inside a
    // process that is exiting, on state nobody is left to keep alive. Latched,
    // their next graceStep() returns false immediately and they escalate to
    // the SIGKILL sweep, which is the whole point of the drain.
    if (d.pending == 0) d.draining = false;
}

ChildProcess::~ChildProcess() { stop(); }

#if !POM2_HAS_CHILD_PROCESS

bool ChildProcess::start(const std::string&, const std::vector<std::string>&,
                         const std::string&, std::string& errOut)
{ errOut = "launching helper programs is not available in this build"; return false; }
bool ChildProcess::isRunning() { return false; }
void ChildProcess::stop(int) {}
void ChildProcess::stopDetached() {}
void ChildProcess::reset() {}
std::string ChildProcess::findOnPath(const std::string&) { return {}; }
int ChildProcess::runConsoleSignalBrokerIfRequested(int, char*[]) { return -1; }

#else

// ═════════════════════════════════════════════════════════════════════════
// POSIX
// ═════════════════════════════════════════════════════════════════════════
#ifndef _WIN32

void ChildProcess::reset() { pid_ = -1; }

namespace {

#if defined(__APPLE__)
#  define POM2_ENVIRON (*_NSGetEnviron())
#else
#  define POM2_ENVIRON (::environ)
#endif

/// Environment variables a helper must NOT inherit.
///
/// `execv()` passes POM2's whole environment through, and two families of
/// variable in it are instructions to the child rather than data:
///
///   * `GS_OPTIONS` / `GS_LIB` / `GS_FONTPATH` — Ghostscript reads GS_OPTIONS
///     as extra COMMAND LINE arguments, and `-dNOSAFER` there overrides the
///     `-dSAFER` PostScriptRender passes explicitly. The whole point of that
///     flag is that a guest-authored PostScript job cannot touch the host
///     filesystem; a variable inherited from the launching shell silently
///     turned it off.
///   * `LD_PRELOAD` / `LD_AUDIT` / `LD_LIBRARY_PATH` / `DYLD_*` — dynamic
///     loader overrides that can redirect the helper to untrusted code.
///
/// Everything else (PATH, HOME, locale, XDG_*, the display) is kept: the
/// helpers are ordinary desktop programs and a sanitised-to-nothing
/// environment breaks them in ways users cannot diagnose.
bool environmentVarIsUnsafe(const char* entry)
{
    static const char* kExactPrefixes[] = {
        "GS_OPTIONS=", "GS_LIB=", "GS_FONTPATH=", "GS_DEVICE=",
        "LD_PRELOAD=", "LD_AUDIT=", "LD_LIBRARY_PATH=",
    };
    for (const char* p : kExactPrefixes) {
        if (std::strncmp(entry, p, std::strlen(p)) == 0) return true;
    }
    // The whole DYLD_ family — DYLD_INSERT_LIBRARIES is the macOS LD_PRELOAD,
    // and DYLD_LIBRARY_PATH / DYLD_FRAMEWORK_PATH reach the same place.
    return std::strncmp(entry, "DYLD_", 5) == 0;
}

enum class Leader { Running, Exited, Gone };

/// How the group leader is doing, WITHOUT reaping it. While its corpse is
/// unreaped its pid, which is the group's id, cannot be given to anybody
/// else, so -group is safe to signal. Gone: it is no longer ours to wait for,
/// and that promise is over.
Leader leaderState(pid_t group)
{
    siginfo_t info{};   // si_pid stays 0 when nothing has exited yet
    if (::waitid(P_PID, static_cast<id_t>(group), &info, WEXITED | WNOHANG | WNOWAIT) != 0)
        return errno == EINTR ? Leader::Running : Leader::Gone;
    return info.si_pid == group ? Leader::Exited : Leader::Running;
}

/// SIGKILL the whole group, again and again for at most `boundMs`, until the
/// leader is a corpse and the sweeps after that have found whoever was left.
///
/// One sweep is not enough: a process forked by a member while the sweep walks
/// the group can miss the signal, and lived on with our output pipe and the
/// loopback port. Measured on macOS 15 (2026-12-29): a shell killed while it
/// started six background jobs left a survivor about one time in two.
///
/// The leader is NOT reaped here, and nothing may signal the group once it
/// is: with the group empty its id is free for another process. The corpse
/// also counts as a member (Linux then answers 0 for ever, so ESRCH alone
/// cannot end the loop), hence the fixed number of sweeps after its death.
void killGroup(pid_t group, int boundMs)
{
    constexpr int kSweepsAfterExit = 4;
    constexpr int kExitedStepMs = 5;
    constexpr int kRunningStepMs = 25;
    int sweeps = 0;
    for (int waited = 0; waited <= boundMs;) {
        const Leader leader = leaderState(group);   // before the sweep: one always follows the exit
        if (leader == Leader::Gone) return;         // the id may be somebody else's by now
        const int why = ::kill(-group, SIGKILL) == 0 ? 0 : errno;
        if (why == ESRCH) return;
        int step = kRunningStepMs;
        if (leader == Leader::Exited) {
            // EPERM: nobody left that we can signal. macOS says so of a group
            // of corpses, and a corpse forks nothing.
            if (why == EPERM || ++sweeps >= kSweepsAfterExit) return;
            step = kExitedStepMs;
        }
        ::usleep(static_cast<useconds_t>(step) * 1000);
        waited += step;
    }
}

}  // namespace

std::vector<std::string> hostProgramEnvironment()
{
    // Only AppRun exports POM2_HOST_LD_LIBRARY_PATH: its presence is the
    // bundle (the AppImage runtime's own APPIMAGE is absent when AppRun is run
    // from an extracted tree).
    std::vector<std::string> out;
    const char* libraries = std::getenv("POM2_HOST_LD_LIBRARY_PATH");
    const char* wasSet = std::getenv("POM2_HOST_LD_LIBRARY_PATH_SET");
    for (char** e = POM2_ENVIRON; e && *e; ++e) {
        bool ours = false;
        if (libraries)
            for (const char* name : {"LD_LIBRARY_PATH=", "POM2_HOST_LD_LIBRARY_PATH=",
                                     "POM2_HOST_LD_LIBRARY_PATH_SET=", "APPIMAGE=", "APPDIR=",
                                     "OWD=", "ARGV0="})
                ours = ours || std::strncmp(*e, name, std::strlen(name)) == 0;
        if (!ours) out.emplace_back(*e);
    }
    if (libraries && wasSet && *wasSet) out.push_back(std::string("LD_LIBRARY_PATH=") + libraries);
    return out;
}

bool ChildProcess::start(const std::string& exePath,
                         const std::vector<std::string>& args,
                         const std::string& workingDir,
                         std::string& errOut)
{
    if (isRunning()) stop();

    if (exePath.empty()) { errOut = "no helper program configured"; return false; }
    // Resolve against the parent's current directory before the child chdirs.
    // Otherwise access() checks one file but execve() can launch another
    // (or fail) using the same relative spelling in the new working directory.
    std::error_code pathError;
    const std::string executablePath = pom2::utf8(std::filesystem::absolute(pom2::fsPath(exePath), pathError));
    if (pathError) {
        errOut = "cannot resolve helper path " + exePath + ": " + pathError.message();
        return false;
    }
    if (::access(executablePath.c_str(), X_OK) != 0) {
        errOut = exePath + ": " + std::strerror(errno);
        return false;
    }

    // Build argv BEFORE forking: allocating between fork() and exec() in a
    // multi-threaded process can deadlock on the allocator's lock, and POM2
    // is very much multi-threaded (CPU worker, audio, link workers).
    std::vector<std::string> owned;
    owned.reserve(args.size() + 1);
    owned.push_back(executablePath);
    for (const auto& a : args) owned.push_back(a);
    std::vector<char*> argv;
    argv.reserve(owned.size() + 1);
    for (auto& s : owned) argv.push_back(const_cast<char*>(s.c_str()));
    argv.push_back(nullptr);

    // The child's environment, filtered — built here for the same reason argv
    // is: no allocation between fork() and exec(). See
    // environmentVarIsUnsafe() for what comes out and why.
    std::vector<char*> envp;
    if (char** e = POM2_ENVIRON) {
        for (; *e != nullptr; ++e)
            if (!environmentVarIsUnsafe(*e)) envp.push_back(*e);
    }
    envp.push_back(nullptr);

    // Descriptor ceiling for the child's close loop, queried BEFORE the fork
    // for the same reason argv is built here: sysconf() is not on the
    // async-signal-safe list.
    long maxFd = ::sysconf(_SC_OPEN_MAX);
    if (maxFd < 3 || maxFd > 65536) maxFd = 65536;

    // The write end is closed automatically by a successful exec. On a
    // pre-exec failure the child sends only fixed-size integers (async-signal
    // safe), allowing start() to report the actual chdir/exec error instead
    // of briefly claiming a dead helper was launched.
    int errorPipe[2] = {-1, -1};
    if (::pipe(errorPipe) != 0) {
        errOut = std::string("pipe: ") + std::strerror(errno);
        return false;
    }
    if (::fcntl(errorPipe[1], F_SETFD, FD_CLOEXEC) != 0) {
        const int e = errno;
        ::close(errorPipe[0]);
        ::close(errorPipe[1]);
        errOut = std::string("fcntl(FD_CLOEXEC): ") + std::strerror(e);
        return false;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        const int e = errno;
        ::close(errorPipe[0]);
        ::close(errorPipe[1]);
        errOut = std::string("fork: ") + std::strerror(e);
        return false;
    }

    if (pid == 0) {
        ::close(errorPipe[0]);
        struct LaunchError { int stage; int error; };
        auto failLaunch = [&](int stage) {
            const LaunchError detail{stage, errno};
            const char* p = reinterpret_cast<const char*>(&detail);
            size_t left = sizeof(detail);
            while (left != 0) {
                const ssize_t n = ::write(errorPipe[1], p, left);
                if (n > 0) { p += n; left -= static_cast<size_t>(n); }
                else if (n < 0 && errno == EINTR) continue;
                else break;
            }
            ::_exit(127);
        };
        // Child. Only async-signal-safe calls from here to execv().
        //
        // New process group: POM2 running in a terminal would otherwise pass
        // its Ctrl-C to the helper as well, killing it out from under us and
        // leaving the emulator convinced it is still there.
        if (::setpgid(0, 0) != 0) failLaunch(0);
        if (!workingDir.empty()) {
            if (::chdir(workingDir.c_str()) != 0) failLaunch(1);
        }

        // Close every inherited descriptor above stdio.
        //
        // fork() dups the ENTIRE descriptor table, and nothing in POM2 opens
        // its sockets with SOCK_CLOEXEC. Without this loop the helper holds a
        // live copy of the SP-over-SLIP listener on 1985, the AI-control
        // server on 6503 and any SSC telnet listener — and keeps them BOUND
        // after POM2 closes its own copy. "Drop peer" then fails to re-bind
        // with EADDRINUSE, and a crash or a SIGKILL of POM2 (no destructor runs, so
        // helper_.stop() never fires) leaves an orphan squatting the port for
        // the next session. That is trap 2 in child_process_test.cpp, and the
        // header's "nothing is inherited beyond stdio" promise — the Win32
        // branch keeps it with bInheritHandles=FALSE, this is the POSIX half.
        //
        // close_range() is one syscall for the whole range; the loop is the
        // fallback for kernels older than 5.9. Both are async-signal-safe.
        bool closedByRange = false;
#if defined(__linux__) && defined(SYS_close_range)
        {
            const unsigned keep = static_cast<unsigned>(errorPipe[1]);
            const bool below = keep <= 3 ||
                ::syscall(SYS_close_range, 3u, keep - 1u, 0u) == 0;
            const bool above =
                ::syscall(SYS_close_range, keep + 1u, ~0u, 0u) == 0;
            closedByRange = below && above;
        }
#endif
        if (!closedByRange) {
            for (int fd = 3; fd < static_cast<int>(maxFd); ++fd) {
                if (fd != errorPipe[1]) ::close(fd);
            }
        }

        // execve, not execv: the third argument is the SCRUBBED environment
        // built above. execv() hands the child `environ` verbatim, GS_OPTIONS
        // and DYLD_INSERT_LIBRARIES included.
        ::execve(argv[0], argv.data(), envp.data());
        failLaunch(2);
    }

    ::close(errorPipe[1]);

    // Set the group from the PARENT too. The child does it as well, and
    // whichever runs first wins — without this, `stop()` can signal the group
    // in the window before the child's own setpgid() lands, and miss it.
    // EACCES simply means the child already exec'd, which is fine.
    ::setpgid(pid, pid);

    struct LaunchError { int stage; int error; } detail{};
    char* dst = reinterpret_cast<char*>(&detail);
    size_t received = 0;
    while (received < sizeof(detail)) {
        const ssize_t n = ::read(errorPipe[0], dst + received,
                                 sizeof(detail) - received);
        if (n > 0) received += static_cast<size_t>(n);
        else if (n < 0 && errno == EINTR) continue;
        else break;  // EOF = exec succeeded
    }
    ::close(errorPipe[0]);
    if (received != 0) {
        int status = 0;
        while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        const char* stage = detail.stage == 0 ? "setpgid" :
                            detail.stage == 1 ? "chdir" : "exec";
        errOut = std::string(stage) + " " +
                 (detail.stage == 1 ? workingDir :
                  detail.stage == 2 ? exePath : std::string{}) + ": " +
                 std::strerror(detail.error);
        reset();
        return false;
    }

    pid_      = static_cast<int>(pid);
    exitCode_ = -1;
    return true;
}

bool ChildProcess::isRunning()
{
    if (pid_ < 0) return false;

    // waitpid, NOT kill(pid, 0): a child that has exited but not been reaped
    // still answers kill(), so the naive check reports it alive forever AND
    // leaves a zombie behind.
    int   status = 0;
    const pid_t r = ::waitpid(pid_, &status, WNOHANG);
    if (r == 0) return true;             // still running
    if (r < 0) {
        if (errno == EINTR) return true; // ask again next tick
        reset();                         // ECHILD: not ours (already reaped)
        return false;
    }
    exitCode_ = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    reset();
    return false;
}

void ChildProcess::stop(int graceMs)
{
    if (pid_ < 0) return;

    // Signal the whole PROCESS GROUP, not just the child.
    //
    // A helper that spawns its own children — a launcher script, or a shell
    // wrapper — leaves them running when only the direct child is killed, and
    // they inherit our stdout pipe. That is not theoretical: it made this
    // file's own test hang under ctest, which waits for every process holding
    // the pipe, while the same test passed when run by hand. In production it
    // would mean a stray FujiNet still holding the loopback port after POM2
    // "stopped" it. The child is its own group leader (setpgid above), so the
    // negated pid addresses exactly its group and nothing else.
    ::kill(-pid_, SIGTERM);

    // Give it the grace period to shut down cleanly — a FujiNet flushing an
    // SD-card image should be allowed to finish. The exit is SEEN here, not
    // reaped: the corpse keeps the group id ours for the sweeps below.
    const pid_t group = pid_;
    const int stepMs = 25;
    bool exited = false;
    for (int waited = 0; waited < graceMs; waited += stepMs) {
        if (leaderState(group) != Leader::Running) { exited = true; break; }
        ::usleep(static_cast<useconds_t>(stepMs) * 1000);
    }

    // Sweep the whole GROUP with SIGKILL no matter how the direct child
    // went. Returning as soon as the direct child exited skipped this, so
    // a wrapper script (run-fujinet) that dies on SIGTERM instantly left
    // its SIGTERM-trapping fujinet grandchild alive after "stop" — still
    // holding the loopback port and contending with the next "start".
    // Killing survivors at stop's conclusion is exactly what the Win32
    // branch's Job Object does when it closes. (A group liveness probe with
    // kill(-group, 0) is NOT usable as a wait condition here: a grandchild
    // zombie still counts as a member, which would stall every stop for the
    // full grace.)
    //
    // Bounded, for the reason stopDetached() gives: SIGKILL is not instant
    // while the child sits in uninterruptible I/O, and stop() runs on the UI
    // thread (NetworkCoordinator) — a blocking wait there froze the window
    // for as long as the kernel kept the process. Past the grace the zombie
    // stays in the process table until POM2 exits (init adopts it only
    // then) — one slot, no memory, nothing running. At least a second even
    // for a zero grace: an ordinary SIGKILLed child needs a few ms to become
    // reapable.
    killGroup(group, graceMs > 1000 ? graceMs : 1000);
    // Reap the corpse; without this the zombie outlives us until POM2 exits.
    (void)isRunning();
    if (!exited) exitCode_ = -1;
    reset();
}

void ChildProcess::stopDetached()
{
    if (pid_ < 0) return;

    // The polite ask happens HERE, synchronously, so the helper starts
    // shutting down at the instant the caller asked for it — only the WAIT is
    // handed off. Same negated pid as stop(): the whole process group.
    const pid_t group = pid_;
    ::kill(-group, SIGTERM);

    // Ownership moves to the thread: this object must not waitpid() for a
    // child somebody else is reaping, and its own destructor must find
    // nothing to do.
    reset();
    exitCode_ = -1;

    // The exception barrier CLAUDE.md requires on every long-lived thread,
    // written out by hand: `pom2::guardedThread` lives in ThreadGuard.h, which
    // is a RUNTIME header, and this file is FOUNDATION — the layer check
    // (cmake/Pom2Architecture.cmake) refuses the include. Nothing in the body
    // below can throw, and if that ever changes the catch is what keeps an
    // escaping exception from calling std::terminate() on the whole emulator.
    // Registered HERE, before the thread starts, so drainDetached() cannot
    // miss a teardown it should have waited for (see DetachedTicket).
    std::thread([group, ticket = DetachedTicket{}] {
        try {
            // The same grace poll stop() does, with the same 25 ms step, and
            // then the same unconditional SIGKILL sweeps of the group — a
            // wrapper script that dies on SIGTERM leaves a SIGTERM-trapping
            // grandchild otherwise, still holding the loopback port.
            constexpr int kGraceMs = 2000;
            constexpr int kStepMs  = 25;
            for (int waited = 0; waited < kGraceMs; waited += kStepMs) {
                if (leaderState(group) != Leader::Running) break;
                // The interruptible sleep: drainDetached() wakes it so the
                // SIGKILL below lands before main() returns, instead of this
                // thread dying with the process still owing it.
                if (!DetachedTicket::graceStep(kStepMs)) break;
            }
            // BOUNDED, not a blocking wait. SIGKILL is not instant when
            // the child is stuck in uninterruptible I/O (an NFS mount, a USB
            // device that stopped answering), and a blocking wait there pins
            // this thread — and therefore its DetachedTicket — forever, so
            // drainDetached() always times out and main() never gets its
            // quiesced shutdown. Sweep for the same grace we already granted,
            // then give up: the process is a zombie the kernel reparents to
            // init when we exit, which costs nothing.
            killGroup(group, kGraceMs);
            // Reap, or the zombie outlives us until POM2 exits. Last: the
            // group id is not ours once this is done.
            int status = 0;
            while (::waitpid(group, &status, WNOHANG) < 0 && errno == EINTR) {}
        } catch (...) {
        }
    }).detach();
}

std::string ChildProcess::findOnPath(const std::string& name)
{
    auto executable = [](const std::string& p) {
        struct stat st{};
        return ::stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
               ::access(p.c_str(), X_OK) == 0;
    };

    // A directory ANY other user can write to is a directory that can hand us
    // a "curl" or a "gs" of somebody else's choosing. On a stock Homebrew
    // macOS `/usr/local/bin` is group-writable by `admin`, and it sat ahead of
    // nothing — PATH was searched first, and whatever PATH said won. Test
    // every candidate directory, wherever it came from, and skip the ones the
    // group or the world can write. Sticky directories (/tmp) are still
    // refused: the sticky bit protects existing entries, not the ability to
    // CREATE the name we are about to look up.
    //
    // One exception, macOS only: a directory writable by the `admin` group
    // (gid 80) or `wheel` (gid 0). Homebrew creates `/opt/homebrew/bin` as
    // `drwxrwxr-x <user>:admin`, so the rule found no Ghostscript on a stock
    // Apple Silicon install (CARDS-011). Every member of those groups can
    // already `sudo`: a planted binary there is nothing they could not do
    // anyway. Any other group, and the world bit, are still refused.
    auto dirIsTrustworthy = [](const std::string& dir) {
        struct stat st{};
        if (::stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
        if (st.st_mode & S_IWOTH) return false;
#ifdef __APPLE__
        const bool privilegedGroup = st.st_gid == 0 || st.st_gid == 80;
#else
        const bool privilegedGroup = false;
#endif
        if ((st.st_mode & S_IWGRP) && !privilegedGroup) return false;
        // Owned by root or by us. Anything else means a third party controls
        // the contents.
        return st.st_uid == 0 || st.st_uid == ::getuid();
    };
    auto lookIn = [&](const std::string& dir) -> std::string {
        if (dir.empty() || dir.front() != '/') return {};   // no relative PATH entries
        if (!dirIsTrustworthy(dir)) return {};
        const std::string cand = dir + "/" + name;
        return executable(cand) ? cand : std::string{};
    };

    if (name.find('/') != std::string::npos)
        return executable(name) ? name : std::string{};

    // The system directories FIRST, then PATH. The old order let a PATH entry
    // shadow /usr/bin/curl for every helper POM2 launches, `gs -dSAFER`
    // included. `/opt/homebrew/bin` is here because that is where an Apple
    // Silicon Homebrew puts the tools. A default install makes it
    // <user>:admin and group-writable, which the filter above allows on
    // macOS; one the world or another group can write is skipped.
    static const char* kSystemDirs[] = {
        "/usr/bin", "/bin", "/usr/sbin", "/sbin", "/opt/homebrew/bin",
    };
    for (const char* d : kSystemDirs)
        if (auto hit = lookIn(d); !hit.empty()) return hit;

    if (const char* path = std::getenv("PATH")) {
        std::string p(path);
        size_t start = 0;
        while (start <= p.size()) {
            const size_t end = p.find(':', start);
            const std::string dir =
                p.substr(start, end == std::string::npos ? std::string::npos
                                                         : end - start);
            if (auto hit = lookIn(dir); !hit.empty()) return hit;
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }

    // The places a FujiNet desktop build actually lands when it was not
    // installed to a PATH directory.
    const std::string homeText = pom2::envUtf8("HOME");
    const char* home = homeText.empty() ? nullptr : homeText.c_str();
    std::vector<std::string> extraDirs = {
        "/usr/local/bin",
        "/opt/" + name,
        "/app/bin",                               // inside a flatpak
    };
    if (home) {
        extraDirs.push_back(std::string(home) + "/.local/bin");
        extraDirs.push_back(std::string(home) + "/bin");
    }
    for (const auto& d : extraDirs)
        if (auto hit = lookIn(d); !hit.empty()) return hit;
    return {};
}

int ChildProcess::runConsoleSignalBrokerIfRequested(int, char*[]) { return -1; }

// ═════════════════════════════════════════════════════════════════════════
// Win32
// ═════════════════════════════════════════════════════════════════════════
#else

namespace {
HANDLE H(void* h) { return static_cast<HANDLE>(h); }

std::wstring quoteWindowsArg(const std::wstring& a)
{
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos)
        return a;
    std::wstring q = L"\"";
    std::size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'"') {
            q.append(slashes * 2 + 1, L'\\');
            q += L'"';
        } else {
            q.append(slashes, L'\\');
            q += c;
        }
        slashes = 0;
    }
    q.append(slashes * 2, L'\\');
    q += L'"';
    return q;
}

/// The POSIX branch's environmentVarIsUnsafe, for Windows: the Ghostscript
/// family is an instruction to the child (`GS_OPTIONS=-dNOSAFER` overrides
/// the `-dSAFER` PostScriptRender passes), and CreateProcessW with a null
/// environment handed it to gswin64c whole. Names are case-insensitive here.
/// Empty result = could not read the environment; the caller inherits.
std::vector<wchar_t> helperEnvironmentBlock()
{
    std::vector<wchar_t> block;
    LPWCH env = GetEnvironmentStringsW();
    if (!env) return block;
    static const wchar_t* kUnsafe[] = {
        L"GS_OPTIONS=", L"GS_LIB=", L"GS_FONTPATH=", L"GS_DEVICE=",
    };
    for (const wchar_t* e = env; *e; e += std::wcslen(e) + 1) {
        bool unsafe = false;
        for (const wchar_t* u : kUnsafe)
            if (_wcsnicmp(e, u, std::wcslen(u)) == 0) { unsafe = true; break; }
        if (!unsafe) block.insert(block.end(), e, e + std::wcslen(e) + 1);
    }
    FreeEnvironmentStringsW(env);
    block.push_back(L'\0');
    if (block.size() == 1) block.push_back(L'\0');   // an empty block is two NULs
    return block;
}

// GenerateConsoleCtrlEvent can only target the caller's console. Launch this
// executable in a tiny broker mode so the long-lived POM2 process never
// attaches to the child's console: its own console is left alone here (the
// one FreeConsole() it makes is at start-up, pom2::releaseOwnConsole() on a
// console Windows opened for POM2 alone, standard streams first moved to NUL
// — HostConsole.cpp), and CRT stdio is never invalidated.
bool launchConsoleSignalBroker(DWORD childPid)
{
    std::vector<wchar_t> self(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, self.data(),
                                      static_cast<DWORD>(self.size()));
    if (n == 0 || n >= self.size()) return false;
    const std::wstring selfPath(self.data(), n);
    std::wstring cmd = quoteWindowsArg(selfPath) +
                       L" --pom2-console-signal-broker " +
                       std::to_wstring(childPid);
    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(selfPath.c_str(), mutableCmd.data(), nullptr, nullptr,
                        FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    const DWORD waited = WaitForSingleObject(pi.hProcess, 2000);
    DWORD code = 1;
    const bool ok = waited == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(pi.hProcess, &code) && code == 0;
    if (waited == WAIT_TIMEOUT) {
        // Do not leave a delayed broker holding only a numeric PID. Once the
        // helper is killed that PID may be reused, and a late AttachConsole
        // could otherwise send Ctrl+C to an unrelated process.
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 1000);
    }
    CloseHandle(pi.hProcess);
    return ok;
}

int runConsoleSignalBroker(DWORD childPid)
{
    if (!AttachConsole(childPid)) return 2;
    if (!SetConsoleCtrlHandler(nullptr, TRUE)) {
        FreeConsole();
        return 3;
    }
    const bool sent = GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0) != FALSE;
    if (sent) Sleep(25);
    FreeConsole();
    return sent ? 0 : 4;
}

std::wstring utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                      s.data(), static_cast<int>(s.size()),
                                      nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                        static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string wideToUtf8(const std::wstring& s)
{
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                                      s.data(), static_cast<int>(s.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(),
                        static_cast<int>(s.size()), out.data(), n,
                        nullptr, nullptr);
    return out;
}
} // namespace

void ChildProcess::reset()
{
    if (handle_) CloseHandle(H(handle_));
    if (job_) CloseHandle(H(job_));
    handle_ = nullptr;
    job_ = nullptr;
}

bool ChildProcess::start(const std::string& exePath,
                         const std::vector<std::string>& args,
                         const std::string& workingDir,
                         std::string& errOut)
{
    if (isRunning()) stop();
    if (exePath.empty()) { errOut = "no helper program configured"; return false; }

    // Win32 takes ONE command line, not an argv array, so every argument has
    // to be quoted the way the CRT will re-split it.
    const std::wstring wideExe = utf8ToWide(exePath);
    const std::wstring wideDir = utf8ToWide(workingDir);
    if (wideExe.empty() || (!workingDir.empty() && wideDir.empty())) {
        errOut = "helper path is not valid UTF-8";
        return false;
    }
    std::wstring cmd = quoteWindowsArg(wideExe);
    for (const auto& a : args) {
        const std::wstring wideArg = utf8ToWide(a);
        if (!a.empty() && wideArg.empty()) {
            errOut = "helper argument is not valid UTF-8";
            return false;
        }
        cmd += L' ';
        cmd += quoteWindowsArg(wideArg);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    // CREATE_NEW_CONSOLE is required for a later Ctrl+C.  Hide that console so
    // launching a helper from the GUI does not pop a terminal window.
    si.dwFlags    = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};

    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) {
        errOut = "CreateJobObject failed (" +
                 std::to_string(GetLastError()) + ")";
        return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                 &limits, sizeof(limits))) {
        errOut = "SetInformationJobObject failed (" +
                 std::to_string(GetLastError()) + ")";
        CloseHandle(job);
        return false;
    }

    // A dedicated console isolates Ctrl+C to the helper tree.  Do not combine
    // CREATE_NEW_PROCESS_GROUP with this: Windows disables Ctrl+C for the root
    // of a newly-created process group.  The Job Object below remains the hard
    // process-tree containment/fallback mechanism.
    std::vector<wchar_t> envBlock = helperEnvironmentBlock();
    if (!CreateProcessW(wideExe.c_str(), mutableCmd.data(), nullptr, nullptr,
                        FALSE,
                        CREATE_NEW_CONSOLE | CREATE_SUSPENDED |
                            (envBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT),
                        envBlock.empty() ? nullptr : envBlock.data(),
                        workingDir.empty() ? nullptr : wideDir.c_str(),
                        &si, &pi)) {
        const DWORD e = GetLastError();
        errOut = exePath + ": CreateProcess failed (" + std::to_string(e) + ")";
        CloseHandle(job);
        return false;
    }
    if (!AssignProcessToJobObject(job, pi.hProcess)) {
        const DWORD e = GetLastError();
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(job);
        errOut = exePath + ": AssignProcessToJobObject failed (" +
                 std::to_string(e) + ")";
        return false;
    }
    if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) {
        const DWORD e = GetLastError();
        TerminateJobObject(job, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(job);
        errOut = exePath + ": ResumeThread failed (" +
                 std::to_string(e) + ")";
        return false;
    }
    CloseHandle(pi.hThread);
    handle_   = pi.hProcess;
    job_      = job;
    exitCode_ = -1;
    return true;
}

bool ChildProcess::isRunning()
{
    if (!handle_) return false;
    DWORD code = 0;
    if (!GetExitCodeProcess(H(handle_), &code)) { reset(); return false; }
    if (code == STILL_ACTIVE) return true;
    exitCode_ = static_cast<int>(code);
    reset();
    return false;
}

void ChildProcess::stop(int graceMs)
{
    if (!handle_) return;
    // FujiNet-PC's documented shutdown is Ctrl+C.  Its dedicated hidden
    // console makes that event addressable without involving POM2's console.
    // If attach/signal fails, skip the grace delay and use the Job Object.
    const bool signalled = launchConsoleSignalBroker(GetProcessId(H(handle_)));

    bool exited = false;
    if (signalled) {
        // Poll in short steps like the POSIX branch, so a helper that does
        // honour the break does not cost the whole grace period either.
        constexpr DWORD stepMs = 25;
        const DWORD grace = graceMs > 0 ? static_cast<DWORD>(graceMs) : 0;
        for (DWORD waited = 0; waited < grace; waited += stepMs) {
            const DWORD wait = (std::min)(stepMs, grace - waited);
            if (WaitForSingleObject(H(handle_), wait) == WAIT_OBJECT_0) {
                exited = true;
                break;
            }
        }
    }
    if (!exited) {
        if (job_) TerminateJobObject(H(job_), 1);
        else TerminateProcess(H(handle_), 1);
    }
    WaitForSingleObject(H(handle_), 1000);
    exitCode_ = -1;
    reset();
}

void ChildProcess::stopDetached()
{
    if (!handle_) return;

    // Ownership of BOTH handles moves to the thread — the job especially:
    // it carries JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE, so closing it here would
    // kill the tree instantly and defeat the grace period this preserves.
    // reset() is bypassed for the same reason (it closes them).
    void* const h = handle_;
    void* const j = job_;
    handle_   = nullptr;
    job_      = nullptr;
    exitCode_ = -1;

    // Hand-written exception barrier — see the POSIX branch for why
    // ThreadGuard.h is not available to this file.
    // Registered HERE, before the thread starts — see the POSIX branch.
    std::thread([h, j, ticket = DetachedTicket{}] {
        try {
            const bool signalled =
                launchConsoleSignalBroker(GetProcessId(H(h)));
            bool exited = false;
            if (signalled) {
                constexpr DWORD stepMs = 25;
                constexpr DWORD grace  = 2000;
                for (DWORD waited = 0; waited < grace; waited += stepMs) {
                    if (WaitForSingleObject(H(h), 0) == WAIT_OBJECT_0) {
                        exited = true;
                        break;
                    }
                    // Interruptible: drainDetached() wakes it so the
                    // TerminateJobObject below lands before main() returns.
                    if (!DetachedTicket::graceStep(static_cast<int>(stepMs)))
                        break;
                }
            }
            if (!exited) {
                if (j) TerminateJobObject(H(j), 1);
                else TerminateProcess(H(h), 1);
            }
            WaitForSingleObject(H(h), 1000);
            CloseHandle(H(h));
            if (j) CloseHandle(H(j));
        } catch (...) {
        }
    }).detach();
}

std::string ChildProcess::findOnPath(const std::string& name)
{
    const std::string exe = (name.size() > 4 &&
                             name.compare(name.size() - 4, 4, ".exe") == 0)
                                ? name : name + ".exe";
    const std::wstring wideExe = utf8ToWide(exe);
    if (wideExe.empty()) return {};
    // An explicit search path, as the POSIX branch does: System32 first, then
    // the ABSOLUTE PATH entries. SearchPathW(nullptr, …) searched the
    // application directory and then the CURRENT directory before System32,
    // so a curl.exe / gswin64c.exe sitting in the folder POM2 was launched
    // from (a double-clicked disk image in an extracted archive) shadowed the
    // real one.
    std::wstring searchPath;
    wchar_t sys[MAX_PATH];
    const UINT sysLen = GetSystemDirectoryW(sys, MAX_PATH);
    if (sysLen > 0 && sysLen < MAX_PATH) searchPath.assign(sys, sysLen);
    const DWORD pathLen = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (pathLen > 0) {
        std::wstring path(pathLen, L'\0');
        path.resize(GetEnvironmentVariableW(L"PATH", &path[0], pathLen));
        std::size_t start = 0;
        while (start <= path.size()) {
            std::size_t end = path.find(L';', start);
            if (end == std::wstring::npos) end = path.size();
            const std::wstring e = path.substr(start, end - start);
            const bool absolute =
                (e.size() >= 3 && std::iswalpha(e[0]) && e[1] == L':' &&
                 (e[2] == L'\\' || e[2] == L'/')) ||
                (e.size() >= 2 && e[0] == L'\\' && e[1] == L'\\');
            if (absolute) {
                if (!searchPath.empty()) searchPath += L';';
                searchPath += e;
            }
            start = end + 1;
        }
    }
    if (searchPath.empty()) return {};
    const DWORD needed = SearchPathW(searchPath.c_str(), wideExe.c_str(), nullptr,
                                     0, nullptr, nullptr);
    if (needed == 0) return {};
    std::vector<wchar_t> buf(static_cast<size_t>(needed) + 1, L'\0');
    wchar_t* filePart = nullptr;
    const DWORD n = SearchPathW(searchPath.c_str(), wideExe.c_str(), nullptr,
                                static_cast<DWORD>(buf.size()), buf.data(),
                                &filePart);
    if (n > 0 && n < buf.size()) return wideToUtf8(std::wstring(buf.data(), n));
    return {};
}

int ChildProcess::runConsoleSignalBrokerIfRequested(int argc, char* argv[])
{
    if (argc != 3 || !argv || !argv[1] || !argv[2] ||
        std::strcmp(argv[1], "--pom2-console-signal-broker") != 0)
        return -1;
    char* end = nullptr;
    const unsigned long raw = std::strtoul(argv[2], &end, 10);
    if (!end || *end != '\0' || raw == 0 || raw > 0xffffffffUL) return 1;
    return runConsoleSignalBroker(static_cast<DWORD>(raw));
}

#endif // _WIN32
#endif // POM2_HAS_CHILD_PROCESS

} // namespace pom2
