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
// HostConsole — the Windows console POM2 is started with, and the one message
// a start that fails must leave on the screen.
//
// POM2.exe is a console program on purpose: `POM2 --help`, the log and the exit
// status work from a terminal, and the shell waits. Started from Explorer, a
// console program gets a console of its own. On Windows 11 that is a Windows
// Terminal window, which opens late: on Windows Server 2025 it came up IN FRONT
// of POM2's window on six relaunches out of six (v1.3.3, 2026-12-18), an empty
// black window over the emulator, and closing it killed POM2.
//
// Two halves: packaging/windows/POM2.manifest asks Windows 11 24H2 for no
// console at all (consoleAllocationPolicy), and `releaseOwnConsole` lets go of
// it on the versions that do not know that element. Pinned by
// tests/windows_launch_test.ps1.

#ifndef POM2_HOST_CONSOLE_H
#define POM2_HOST_CONSOLE_H

#include <string>

namespace pom2 {

/// Let go of a console that Windows opened for POM2 alone. One shared with a
/// shell is kept, and so is a redirected stream. Call once, after the command
/// line is handled and before the window is made. No-op except on Windows.
void releaseOwnConsole();

/// A start that cannot go on: the message goes to stderr, and to a dialog when
/// nobody would read it (Windows, after `releaseOwnConsole`: no shell shares
/// the console AND stderr is neither a file nor a pipe — a modal dialog in a
/// start whose parent reads the pipe would block it forever).
void reportStartupFailure(const std::string& message);

}  // namespace pom2

#endif  // POM2_HOST_CONSOLE_H
