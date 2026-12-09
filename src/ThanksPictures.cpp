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
    float       rounding;
};

// What each picture is, and how large it may be (pic/credits/README.txt has
// its source and licence). The credits roll on black, so objects and logos
// are cut out on a transparent background and drawn square-cornered; the
// photographs of people and scenes stay rectangles, their corners rounded.
//
// Sizes follow one rule so the credits roll at an even rhythm: about the
// same AREA for every picture — a square one about 12 lines wide, a wide one
// wider and lower (width ~ 12 x sqrt(aspect) lines), a logo a little less
// (~9.5 x sqrt(aspect)), nothing taller than 13 lines. maxShare lets the
// line limit decide in the default 640-pixel window and only narrows a
// picture in a narrower one. Every file is about twice its drawn width in
// pixels, so a 2x screen draws it 1:1 and a 1x screen halves it.
constexpr Entry kEntries[] = {
    // French Touch's original logo, 560x150 hi-res dots stored as 2x4
    // texels (1120x600): one texel is half a screen pixel, so a dot is one
    // pixel wide on any screen.
    {"frenchtouch",   "pic/french_touch_logo.png",             0.5f, 22.0f, 0.60f, 0.0f},
    {"apple2",        "pic/apple_ii_logo.png",                 0.0f, 16.0f, 0.45f, 0.0f},
    {"woz1983",       "pic/credits/woz_1983.jpg",              0.0f, 12.5f, 0.32f, 0.05f},
    {"systemmaster",  "pic/credits/disk_ii_system_master.png", 0.0f, 12.5f, 0.32f, 0.0f},
    {"apple2c",       "pic/credits/apple_iic.png",             0.0f, 11.5f, 0.30f, 0.0f},
    {"mame",          "pic/credits/mame_logo.png",             0.0f, 17.5f, 0.42f, 0.0f},
    {"applewin",      "pic/credits/applewin_logo.png",         0.0f, 16.5f, 0.40f, 0.0f},
    {"fujinet",       "pic/credits/fujinet_logo.png",          0.0f, 16.5f, 0.40f, 0.0f},
    // ADTPro's logo, as its client draws it on the Apple II's text screen:
    // 259x48 screen pixels stored as 4x4 texels (1036x192), so one texel is
    // half a screen pixel and an Apple pixel two on any screen, as French
    // Touch's; held to 20 lines wide.
    {"adtpro",        "pic/credits/adtpro_logo.png",           0.5f, 20.0f, 0.50f, 0.0f},
    {"iicathome",     "pic/credits/iic_at_home.jpg",           0.0f, 16.0f, 0.40f, 0.05f},
    {"diskiiart",     "pic/credits/disk_ii_art.png",           0.0f, 15.5f, 0.38f, 0.0f},
    {"imagewriter",   "pic/credits/imagewriter_ii.png",        0.0f, 14.5f, 0.36f, 0.0f},
    {"diskiicard",    "pic/credits/disk_ii_card.png",          0.0f, 15.5f, 0.38f, 0.0f},
    {"mos6502",       "pic/credits/mos_6502.png",              0.0f, 17.0f, 0.41f, 0.0f},
    {"mockingboard",  "pic/credits/mockingboard_v1.png",       0.0f, 18.0f, 0.43f, 0.0f},
    {"apple1",        "pic/credits/apple_1.jpg",               0.0f, 20.0f, 0.48f, 0.05f},
    {"sather",        "pic/credits/jim_sather.jpg",            0.0f, 14.5f, 0.36f, 0.05f},
    {"chatmauve",     "pic/credits/le_chat_mauve.png",         0.0f, 13.5f, 0.34f, 0.0f},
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
    slot->picture.rounding = entry->rounding;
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
