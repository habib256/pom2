// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "ThanksPictures.h"

#include "Pom2GL.h"
#include "ResourcePaths.h"

#include "stb_image.h"

#include <cstring>

namespace pom2 {
namespace {

struct Entry {
    const char* key;
    const char* file;
    float       screenPixelsPerTexel;
    float       maxLines;
    float       maxShare;
};

// What each picture is, and how large it may be (pic/credits/README.txt has
// its source and licence). Sizes are kept close to one another, so the
// credits roll at an even rhythm: logos about a third of the window, photos
// a little less, nothing taller than a dozen lines.
constexpr Entry kEntries[] = {
    // French Touch's original logo, 560x150 hi-res dots stored as 2x4
    // texels (1120x600): one texel is half a screen pixel, so a dot is one
    // pixel wide on any screen.
    {"frenchtouch",   "pic/french_touch_logo.png",           0.5f, 22.0f, 0.60f},
    {"apple2",        "pic/apple_ii_logo.png",               0.0f, 16.0f, 0.45f},
    {"woz1983",       "pic/credits/woz_1983.jpg",            0.0f, 10.0f, 0.32f},
    {"systemmaster",  "pic/credits/disk_ii_system_master.jpg", 0.0f, 12.0f, 0.36f},
    {"apple2c",       "pic/credits/apple_iic.jpg",           0.0f, 11.0f, 0.34f},
    {"mame",          "pic/credits/mame_logo.png",           0.0f, 15.0f, 0.42f},
    {"applewin",      "pic/credits/applewin_logo.png",       0.0f, 14.0f, 0.40f},
    {"fujinet",       "pic/credits/fujinet_logo.png",        0.0f, 14.0f, 0.40f},
    // ADTPro's own 32x32 icon: two screen pixels a texel, square-edged.
    {"adtpro",        "pic/credits/adtpro_icon.png",         2.0f, 4.0f,  0.20f},
    {"iicathome",     "pic/credits/iic_at_home.jpg",         0.0f, 14.0f, 0.42f},
    {"diskiiart",     "pic/credits/disk_ii_art.png",         0.0f, 12.0f, 0.36f},
    {"imagewriter",   "pic/credits/imagewriter_ii.jpg",      0.0f, 10.0f, 0.30f},
    {"diskiicard",    "pic/credits/disk_ii_card.jpg",        0.0f, 13.0f, 0.38f},
    {"mos6502",       "pic/credits/mos_6502.jpg",            0.0f, 13.0f, 0.38f},
    {"mockingboard",  "pic/credits/mockingboard_v1.jpg",     0.0f, 15.0f, 0.42f},
    {"apple1",        "pic/credits/apple_1.jpg",             0.0f, 14.0f, 0.40f},
    {"sather",        "pic/credits/jim_sather.jpg",          0.0f, 13.0f, 0.38f},
    {"chatmauve",     "pic/credits/le_chat_mauve.jpg",       0.0f, 11.0f, 0.32f},
};

} // namespace

const ThanksPictures::Picture* ThanksPictures::get(const char* key)
{
    Slot* slot = nullptr;
    for (Slot& s : slots_)
        if (s.key == key) { slot = &s; break; }
    if (!slot) {
        slots_.push_back(Slot{key, false, {}});
        slot = &slots_.back();
    }
    if (slot->tried) return slot->picture.texture ? &slot->picture : nullptr;
    slot->tried = true;

    const Entry* entry = nullptr;
    for (const Entry& e : kEntries)
        if (std::strcmp(e.key, key) == 0) { entry = &e; break; }
    if (!entry) return nullptr;
    const std::string path = findResource(entry->file);
    if (path.empty()) return nullptr;
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!pixels) return nullptr;

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    // LINEAR when reduced for every picture. Pixel art is NEAREST when
    // enlarged, so its dots keep square edges; the French Touch logo's 2:1
    // reduction on a 1x screen averages texels of ONE dot (each dot is 2x4
    // identical texels) and stays exact.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER,
                    entry->screenPixelsPerTexel > 0.0f ? GL_NEAREST : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    stbi_image_free(pixels);

    slot->picture.texture = tex;
    slot->picture.width = w;
    slot->picture.height = h;
    slot->picture.screenPixelsPerTexel = entry->screenPixelsPerTexel;
    slot->picture.maxLines = entry->maxLines;
    slot->picture.maxShare = entry->maxShare;
    return &slot->picture;
}

void ThanksPictures::release()
{
    for (Slot& s : slots_) {
        if (s.picture.texture) {
            GLuint t = s.picture.texture;
            glDeleteTextures(1, &t);
        }
        s.picture = Picture{};
        s.tried = false;
    }
}

} // namespace pom2
