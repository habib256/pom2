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

#include "SessionEndHost.h"

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
// ShutdownBlockReasonCreate exists from Windows Vista (0x0600).
#  if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0601
#    undef _WIN32_WINNT
#    define _WIN32_WINNT 0x0601
#  endif
#  include <windows.h>
#  ifndef GLFW_INCLUDE_NONE
#    define GLFW_INCLUDE_NONE
#  endif
#  include <GLFW/glfw3.h>
#  define GLFW_EXPOSE_NATIVE_WIN32
#  include <GLFW/glfw3native.h>

namespace {

WNDPROC     gPrevProc = nullptr;
GLFWwindow* gWindow   = nullptr;
void      (*gSave)(GLFWwindow*) = nullptr;

LRESULT CALLBACK sessionEndWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_QUERYENDSESSION) return TRUE;   // never holds the session up
    if (msg == WM_ENDSESSION) {
        // wParam FALSE: another program refused, the session goes on.
        if (wp != FALSE && gSave) {
            // Past about 5 s Windows shows its "closing apps" screen: this is
            // the line it gives for POM2 there.
            ShutdownBlockReasonCreate(hwnd, L"Saving disks and settings");
            auto save = gSave;
            gSave = nullptr;
            save(gWindow);
            ShutdownBlockReasonDestroy(hwnd);
            glfwSetWindowShouldClose(gWindow, GLFW_TRUE);
        }
        return 0;
    }
    return CallWindowProcW(gPrevProc, hwnd, msg, wp, lp);
}

} // namespace

namespace pom2 {

void installSessionEndHook(GLFWwindow* window, void (*save)(GLFWwindow*))
{
    if (gPrevProc || !window) return;
    HWND hwnd = glfwGetWin32Window(window);
    if (!hwnd) return;
    gPrevProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    if (!gPrevProc) return;
    gWindow = window;
    gSave   = save;
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(sessionEndWndProc));
}

} // namespace pom2

#else

namespace pom2 {
void installSessionEndHook(GLFWwindow*, void (*)(GLFWwindow*)) {}
} // namespace pom2

#endif
