// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Implement these operations once in the host renderer. An existing texture
// can be updated in place if its dimensions and filtering have not changed.
namespace pom2::toolgraphics {
void uploadRgba(unsigned& id, const void* pixels, int w, int h, bool smooth,
                bool mipmaps = false, bool sameSize = false);
// ImGui draw callback for the heatmap glow. Follow with ResetRenderState.
void additiveBlend();
void release(unsigned& id);
}
