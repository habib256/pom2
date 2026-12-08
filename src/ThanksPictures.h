// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ThanksPictures — the pictures of Help ▸ Thank you (ThanksCredits.h, kind
// 4), loaded the first time the credits roll over them. One table says
// which file each key is, how large it may be drawn and whether it is pixel
// art; pic/credits/README.txt says where each comes from and under what
// licence, and the credits print that under the picture.
//
// It owns the textures; MainWindow calls release() while the GL context is
// still current (MainWindow::releaseGlResources).

#ifndef POM2_THANKS_PICTURES_H
#define POM2_THANKS_PICTURES_H

#include <string>
#include <vector>

namespace pom2 {

class ThanksPictures
{
public:
    struct Picture {
        unsigned texture = 0;
        int      width = 0, height = 0;   ///< texels
        /// 0: a photograph or a logo, drawn smooth. Otherwise pixel art,
        /// drawn so that one texel is this many SCREEN pixels (whole
        /// pixels, square edges) — shrunk smoothly only when that does not
        /// fit the limits below.
        float    screenPixelsPerTexel = 0.0f;
        float    maxLines = 0.0f;   ///< widest, in lines of text (the font's height)
        float    maxShare = 0.0f;   ///< widest, as a share of the window's width
        /// 0: drawn square-cornered (a cut-out or a logo, whose own alpha
        /// gives its outline). Otherwise a photograph, its corners rounded
        /// by this share of its shorter side.
        float    rounding = 0.0f;
    };

    ThanksPictures() = default;
    ThanksPictures(const ThanksPictures&) = delete;
    ThanksPictures& operator=(const ThanksPictures&) = delete;

    /// The picture `key` names (ThanksCredits.h), loaded on first use; null
    /// when the key is unknown or its file is missing or unreadable.
    const Picture* get(const char* key);
    /// Delete every texture (GL context current).
    void release();

private:
    struct Slot {
        std::string key;
        bool        tried = false;
        Picture     picture;
    };
    std::vector<Slot> slots_;
};

} // namespace pom2

#endif // POM2_THANKS_PICTURES_H
