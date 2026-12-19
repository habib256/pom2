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

#include "PanelTexture.h"
#include "Pom2GL.h"
#include "ResourcePaths.h"
#include "stb_image.h"

namespace pom2 {

unsigned loadPanelTexture(const std::string& resource, int& width, int& height,
                          std::string* error, bool pixelArt)
{
    width = height = 0;
    if (error) error->clear();
    const auto path = findResource(resource);
    if (path.empty()) {
        if (error) *error = "not found in any resource search dir";
        return 0;
    }
    int w = 0, h = 0;
    auto* pixels = stbi_load(path.c_str(), &w, &h, nullptr, STBI_rgb_alpha);
    if (!pixels) {
        const char* reason = stbi_failure_reason();
        if (error) *error = reason ? reason : "decode failed";
        return 0;
    }

    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    if (texture) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, pixelArt ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous));
        width = w;
        height = h;
    } else if (error) {
        *error = "texture allocation failed";
    }
    stbi_image_free(pixels);
    return texture;
}

} // namespace pom2
