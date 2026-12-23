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

// Voxel3DRenderer::createTargets against a size the driver refuses.
// glTexImage2D past GL_MAX_TEXTURE_SIZE is GL_INVALID_VALUE and leaves the
// previous storage attached, so the framebuffer stays complete at the OLD
// size: it was taken as accepted, and the 3D view then rendered with a
// viewport larger than its target.
//
// Needs a GL 3.2 context; exits 77 (ctest SKIP) where none can be made.

#include "Voxel3DRenderer.h"

#include "Pom2GL.h"

#include <GLFW/glfw3.h>

#include <cstdio>

namespace pom2 {
struct Voxel3DTargetsProbe {
    static bool create(Voxel3DRenderer& r, int w, int h) { return r.createTargets(w, h); }
    static unsigned int texture(const Voxel3DRenderer& r) { return r.colorTex_; }
};
}

namespace {

int g_fail = 0;

void check(bool ok, const char* what)
{
    std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

// The storage the texture really has.
bool textureIs(const pom2::Voxel3DRenderer& r, int w, int h)
{
    GLint tw = 0, th = 0;
    glBindTexture(GL_TEXTURE_2D, pom2::Voxel3DTargetsProbe::texture(r));
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &tw);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &th);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tw == w && th == h;
}

} // namespace

int main()
{
    if (!glfwInit()) {
        std::printf("SKIP: glfwInit failed (no display)\n");
        return 77;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(64, 64, "voxel3d_targets", nullptr, nullptr);
    if (!win) {
        std::printf("SKIP: no GL 3.2 context available\n");
        glfwTerminate();
        return 77;
    }
    glfwMakeContextCurrent(win);

    {
        using Probe = pom2::Voxel3DTargetsProbe;
        pom2::Voxel3DRenderer r;
        // process() loads the entry points and compiles the shader; a frame of
        // an empty texture is enough.
        GLuint src = 0;
        glGenTextures(1, &src);
        glBindTexture(GL_TEXTURE_2D, src);
        const unsigned char black[4] = { 0, 0, 0, 255 };
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, black);
        r.superSample = 1;
        const unsigned int out = r.process(src, 64, 48, pom2::Mat4{});
        if (!r.available()) {
            std::printf("SKIP: Voxel3DRenderer unavailable\n");
            glfwDestroyWindow(win);
            glfwTerminate();
            return 77;
        }
        check(out != 0 && textureIs(r, 64, 48), "a first size is allocated");

        GLint maxTex = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
        const int tooWide = maxTex + 1000;

        check(Probe::create(r, 300, 200) && textureIs(r, 300, 200), "300x200 is allocated");
        check(!Probe::create(r, tooWide, 200), "a width past the driver's limit is refused");
        check(!Probe::create(r, tooWide, 200), "and refused again, not retried as current");
        check(Probe::create(r, 300, 200) && textureIs(r, 300, 200), "300x200 comes back");

        // An error left by someone else is not this allocation's.
        glEnable(0xFFFF);
        check(Probe::create(r, 320, 200) && textureIs(r, 320, 200),
              "an older GL error does not refuse a good size");
        r.releaseGL();
        glDeleteTextures(1, &src);
    }

    glfwDestroyWindow(win);
    glfwTerminate();
    std::printf("voxel3d_targets: %s\n", g_fail ? "FAILED" : "OK");
    return g_fail ? 1 : 0;
}
