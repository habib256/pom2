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

#pragma once

// The end of a Windows session (sign-out, shutdown, restart, an installer's
// Restart Manager) with POM2 open.
//
// [B] Microsoft Learn, "WM_QUERYENDSESSION" and "WM_ENDSESSION": the first
// asks, and is to be answered at once; the second tells, with wParam TRUE
// when the session really ends, and the process may be killed any time after
// the window procedure returns. So whatever must reach the disk is written
// INSIDE that message: a close request for the main loop would come too late.
// [C] GLFW 3.4 (win32_window.c) handles neither: DefWindowProc agrees, and
// without this hook the process dies without its quit saves.
//
// Other hosts: nothing to install. macOS sends a quit through GLFW, Linux a
// SIGTERM or SIGHUP; both reach the ordinary quit.

struct GLFWwindow;

namespace pom2 {

/// Once, on the thread that owns `window`. `save` runs on that thread, inside
/// WM_ENDSESSION, at most once; the window is then asked to close, for a
/// process that is left alive (Restart Manager).
void installSessionEndHook(GLFWwindow* window, void (*save)(GLFWwindow*));

} // namespace pom2
