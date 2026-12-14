// POM2 — GPL-3.0-or-later
//
// HostPause — give up the processor for a few milliseconds of HOST time.
//
// For a bounded retry against another PROCESS (MediaFileLock.h, the turn two
// POM2 take to save one image), where there is nothing to be told by. It lives
// in the foundation layer because the layers above may not name <thread>
// (cmake/Pom2Architecture.cmake): no emulated time depends on it, and it is
// never called with `stateMutex` held.

#ifndef POM2_HOST_PAUSE_H
#define POM2_HOST_PAUSE_H

#if defined(_WIN32)
// <windows.h>'s own declaration, without the header and its macros.
extern "C" __declspec(dllimport) void __stdcall Sleep(unsigned long milliseconds);
#elif !defined(__EMSCRIPTEN__)
#  include <ctime>
#endif

namespace pom2 {

inline void hostPauseMs(unsigned milliseconds)
{
#if defined(_WIN32)
    ::Sleep(milliseconds);
#elif defined(__EMSCRIPTEN__)
    (void)milliseconds;   // one thread, one process: nothing to wait for
#else
    const struct timespec span { static_cast<time_t>(milliseconds / 1000),
                                 static_cast<long>(milliseconds % 1000) * 1000000L };
    (void)::nanosleep(&span, nullptr);   // cut short by a signal: the caller retries
#endif
}

}  // namespace pom2

#endif  // POM2_HOST_PAUSE_H
