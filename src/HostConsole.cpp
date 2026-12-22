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
// HostConsole — see HostConsole.h.

#include "HostConsole.h"

#include <cstdio>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>

#include "Utf8Path.h"
#endif

namespace pom2 {

#if defined(_WIN32)
namespace {
/// Nobody would read stderr: no shell shares the console, and the stream is
/// not a file or a pipe someone else holds. Decided before releaseOwnConsole
/// sends a console stream to NUL.
bool gFailureNeedsDialog = false;

/// stderr goes to a file or a pipe: whoever started POM2 reads it. A parent
/// without a console that passes pipes (a script, a service, a CI step, a
/// .NET or Python launcher with CreateNoWindow) gives POM2 no console or one
/// of its own, and a modal dialog there blocked an unattended start forever.
bool stderrIsCaptured()
{
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err == nullptr || err == INVALID_HANDLE_VALUE) return false;
    const DWORD type = GetFileType(err);
    return type == FILE_TYPE_PIPE || type == FILE_TYPE_DISK;
}

/// A standard stream still on the console goes to NUL before the console is
/// let go: the handle value it holds may be given to the next file POM2 opens,
/// and the log would then be written into that file. A redirected stream
/// (`POM2 > log.txt`) is not a console and stays as it is.
void detachStream(std::FILE* stream, const char* mode)
{
    const int fd = _fileno(stream);
    if (fd >= 0 && !_isatty(fd)) return;
    std::FILE* reopened = nullptr;
    (void)freopen_s(&reopened, "NUL", mode, stream);
}
}
#endif

void releaseOwnConsole()
{
#if defined(_WIN32)
    // How many processes share this console: 0 = there is none, 1 = Windows
    // made it for POM2 alone, more = a shell is waiting on the other side.
    DWORD pids[2];
    const DWORD sharing = GetConsoleProcessList(pids, 2);
    gFailureNeedsDialog = sharing <= 1 && !stderrIsCaptured();
    if (sharing != 1) return;
    detachStream(stdin, "r");
    detachStream(stdout, "w");
    detachStream(stderr, "w");
    FreeConsole();
#endif
}

void reportStartupFailure(const std::string& message)
{
    std::fprintf(stderr, "POM2: %s\n", message.c_str());
#if defined(_WIN32)
    if (gFailureNeedsDialog)
        MessageBoxW(nullptr, fsPath(message).c_str(), L"POM2 cannot start",
                    MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
#endif
}

}  // namespace pom2
