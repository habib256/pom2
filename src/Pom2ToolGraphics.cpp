// SPDX-License-Identifier: GPL-3.0-or-later
#include "ToolGraphics.h"
#include "Pom2GL.h"
#if !POM2_GL_ES && !defined(__APPLE__)
#include <GLFW/glfw3.h>
#endif

namespace pom2::toolgraphics {
void uploadRgba(unsigned int& texture, const void* pixels, int w, int h, bool smooth, bool mipmaps, bool sameSize)
{
    GLint previous;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    if (texture && sameSize && !mipmaps) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glBindTexture(GL_TEXTURE_2D, previous);
        return;
    }
    if (!texture) glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    const GLint filter = smooth ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (mipmaps) {
#if POM2_GL_ES || defined(__APPLE__)
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
#else
        static const auto generate = reinterpret_cast<PFNGLGENERATEMIPMAPPROC>(
            glfwGetProcAddress("glGenerateMipmap"));
        if (generate) {
            generate(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        } else {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        }
#endif
    }
    glBindTexture(GL_TEXTURE_2D, previous);
}

void additiveBlend()
{
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
}

void release(unsigned& id)
{
    if (id) glDeleteTextures(1, &id);
    id = 0;
}
}
