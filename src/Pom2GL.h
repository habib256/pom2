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

// Pom2GL.h — the platform-correct OpenGL header. Include this, never a bare GL
// header. The tier (desktop GL vs GLES) comes from Pom2Build.h, so the WASM and
// Raspberry Pi builds follow the same decision.
//
// Two traps of the Windows SDK's <GL/gl.h>:
//   * It is NOT self-contained: WINGDIAPI and APIENTRY come from <windows.h>.
//     Included first, it yields "syntax error: 'void' should be preceded by ';'".
//   * It is frozen at OpenGL 1.1 (1995): GL_CLAMP_TO_EDGE (GL 1.2) and anything
//     newer are undeclared. <GL/glext.h> supplies them.

#ifndef POM2_GL_H
#define POM2_GL_H

#include "Pom2Build.h"

#if POM2_GL_ES
// GLES 3.0: WebGL2 in the browser, Mesa V3D on a Raspberry Pi. One header,
// self-contained, and it declares every entry point we call.
#  include <GLES3/gl3.h>
#elif defined(__APPLE__)
// Apple's gl3.h is the core-profile header matching the GL 3.2 context main.cpp
// requests. GL_SILENCE_DEPRECATION is already set by CMake for this target.
#  include <OpenGL/gl3.h>
#else
#  ifdef _WIN32
// MUST precede <GL/gl.h> — see the header comment above. LEAN_AND_MEAN keeps
// the include cone small, NOMINMAX stops windows.h defining min/max as macros
// and breaking std::min / std::max at every call site.
#    ifndef WIN32_LEAN_AND_MEAN
#      define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#      define NOMINMAX
#    endif
#    include <windows.h>
#  endif
#  include <GL/gl.h>
// GL 1.2+ enums and the GL 2.0+ function-pointer typedefs (PFNGL*PROC) that the
// dynamic loaders in OpenGLShader.cpp / CrtEffectStack.cpp / NtscPostProcessor.cpp
// declare their entry points with.
#  include <GL/glext.h>
#endif

#endif  // POM2_GL_H
