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

// ScreenLead — where the window puts a 567-dot frame (Apple2Display::
// kWidthLead: 40 and 80 columns on one screen, the second 7 dots further
// left). The 40-column picture must not move nor change scale when such a
// frame comes, so the 7 dots go in the free space on its left. Without that
// space (a window as wide as the picture, the monitor artwork) the frame is
// drawn in the picture's own width, 1.2 % narrower.
//
// The mouse is projected onto `rectX` / `rectW`, the 560 dots of the
// 40-column picture, in both cases.

#ifndef POM2_SCREEN_LEAD_H
#define POM2_SCREEN_LEAD_H

namespace pom2 {

struct ScreenLead {
    float x = 0.0f, w = 0.0f;           // the image, x from the picture's left edge
    float rectX = 0.0f, rectW = 0.0f;   // the 40-column picture inside it
};

inline ScreenLead placeScreenLead(float pictureW, float freeLeft, int frameDots, int leadDots)
{
    const int dots = frameDots - leadDots;
    if (leadDots <= 0 || dots <= 0) return {0.0f, pictureW, 0.0f, pictureW};
    const float lead = pictureW * static_cast<float>(leadDots) / static_cast<float>(dots);
    if (freeLeft >= lead) return {-lead, pictureW + lead, 0.0f, pictureW};
    const float squeezed = pictureW * static_cast<float>(leadDots) / static_cast<float>(frameDots);
    return {0.0f, pictureW, squeezed, pictureW - squeezed};
}

} // namespace pom2

#endif // POM2_SCREEN_LEAD_H
