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

// CardVideoSource — a slot card that generates its OWN picture and, under a
// guest-visible condition, takes the monitor over from the Apple's video.
//
// The Videx Videoterm is the case (VidexVideotermCard.h): an 80-column card
// with its own CRTC, VRAM and character generator, whose output goes to the
// monitor through a "soft video switch" instead of the motherboard's video.
// Apple2Display holds non-owning pointers to up to two of these (a source and
// an alternate, cardVideoFor) and, for a frame
// where `ownsScreen()` holds, presents the card's picture instead of painting
// the Apple's.
//
// An abstract seam rather than the concrete card on purpose: Apple2Display.cpp
// is linked by ~50 test and tool targets that list their sources by hand, and
// a direct call into the card would add the card (and its CRTC) to every one
// of those link lines. Through this header the display depends on nothing it
// has to link.

#ifndef POM2_CARD_VIDEO_SOURCE_H
#define POM2_CARD_VIDEO_SOURCE_H

#include <cstdint>
#include <string>

namespace pom2 {

class CardVideoSource
{
public:
    virtual ~CardVideoSource() = default;

    /// Does the card's picture replace the Apple's for a frame whose
    /// published soft switches are `textMode` (TEXT, $C050/$C051) and `an0`
    /// (annunciator 0, $C058/$C059)?
    virtual bool ownsScreen(bool textMode, bool an0) const = 0;

    /// Does the card have a picture of its own to show THIS frame, whatever
    /// the soft switches say? Under "Card video" (a monitor cabled to the
    /// card alone) and in the Card Monitor tab, a card answering false shows
    /// the Apple's video as the card draws it (appleModeRules) instead of a
    /// picture it is not producing. Default: always — a Videoterm's or an
    /// E-Z Color's own controller is always running. The VidHD answers its
    /// Super Hi-Res flag (NEWVIDEO bit 7): with it clear, its one output
    /// (HDMI) carries the Apple's modes, never aux RAM read as SHR (bug hunt
    /// 2026-12-17).
    virtual bool hasOwnPictureNow() const { return true; }

    /// The picture's geometry in output pixels, asked every frame: fixed for
    /// most cards, the UltraTerm's follows its CRTC (R1, R6, R9, R8).
    /// 0 = nothing to show.
    virtual int pictureWidth()  const = 0;
    virtual int pictureHeight() const = 0;
    /// The dot clock of that picture, Hz (the glass pass's cable bandwidth);
    /// 0 = not known, taken as the Apple's.
    virtual double dotClockHz() const { return 0.0; }

    /// Paint the whole picture into `dst` (pictureWidth() × pictureHeight(),
    /// row-major, 0xAABBGGRR like every Apple2Display buffer). `lit` is the
    /// monitor's phosphor colour for a lit dot, `dark` for an unlit one.
    /// `emuCycles` / `cpuHz` place the frame in EMULATED time, for anything
    /// that blinks. Called under stateMutex, like the rest of render().
    virtual void paintPicture(uint32_t* dst, uint32_t lit, uint32_t dark,
                              uint64_t emuCycles, double cpuHz) const = 0;

    /// When the card does NOT own the screen: does it colour the Apple's
    /// TEXT? `fg` / `bg` are colours as 0xAABBGGRR. Default: no.
    virtual bool textColours(uint32_t& /*fg*/, uint32_t& /*bg*/) const { return false; }

    /// The colour of the border around the picture, as 0xAABBGGRR, or 0 for
    /// none (the window's own background shows). Default: none.
    virtual uint32_t borderColour() const { return 0; }

    /// The frame-start argument that asks for the values in force NOW,
    /// whatever happened during the frame (a stopped machine, a test).
    static constexpr uint64_t kLatestFrame = ~uint64_t{0};
    /// textColours() / borderColour() for one LINE of a frame whose line 0
    /// starts at beam cycle `frameStart` (Memory::videoPublishedFrameStart):
    /// for a card that follows its registers along the beam (the VidHD).
    /// `line` 0-199. Default: the frame's one value.
    virtual bool textColoursAt(uint64_t /*frameStart*/, int /*line*/,
                               uint32_t& fg, uint32_t& bg) const { return textColours(fg, bg); }
    virtual uint32_t borderColourAt(uint64_t /*frameStart*/, int /*line*/) const { return borderColour(); }

    /// The border's thickness, as a fraction of the picture's width (each
    /// side) and height (top and bottom), for a frame that shows the card's
    /// own picture (`cardPicture`) or the Apple's. Default: a IIgs's, as
    /// KEGS draws it (32 of 640 columns, 16 of 200 lines).
    struct BorderGeometry { float side = 32.0f / 640.0f; float top = 16.0f / 200.0f; };
    virtual BorderGeometry borderGeometry(bool /*cardPicture*/) const { return {}; }

    /// The card has frozen its picture (the VidHD's $C06E pause): the
    /// monitor keeps the last frame, the card's or the Apple's, whatever the
    /// machine does meanwhile. Default: never.
    virtual bool holdsPicture() const { return false; }
    /// Never the same for two machines' pictures: a restore changes it, and
    /// so does a new card, whose address may be the old one's. A held frame
    /// is this epoch's own.
    virtual uint64_t pictureEpoch() const { return 0; }

    /// How the card draws the APPLE's own modes this frame, when the card's
    /// picture stands for the monitor (the VidHD's Control Panel and
    /// NEWVIDEO bit 5). The default changes nothing: the user's display mode.
    struct AppleModeRules {
        bool monoHiRes  = false;   ///< HGR in white on black
        bool monoDouble = false;   ///< DHGR in white on black, 560 dots
        bool grey       = false;   ///< every graphics mode in grey
        /// The MIXED band's text stays crisp (not the user's MIXED text choice).
        bool crispMixedText = false;
        /// The card draws the Apple's modes from the bus, not from the
        /// motherboard's video signal: no 7-dot lead between them.
        bool drawsAppleModes = false;
        /// 16 colours (0xAABBGGRR) for lo-res and double lo-res, or null.
        const uint32_t* loResPalette = nullptr;
    };
    virtual AppleModeRules appleModeRules() const { return {}; }

    /// Can the card put its picture on the Apple's monitor by a rule of its
    /// own (`ownsScreen` can hold)? The Videoterm, the UltraTerm and the VidHD
    /// can; the E-Z Color, whose picture only ever went to a monitor of its
    /// own, cannot. Decides who gets the Apple II Screen when two such cards
    /// are plugged (preferScreenSource).
    virtual bool takesMonitor() const { return true; }
};

/// The display holds ONE card picture. With two cards that have one, the
/// one that can take the Apple's monitor gets it whatever the slot order —
/// a Videoterm's 80 columns used to vanish behind an E-Z Color in a higher
/// slot (bug hunt 2026-10-31). Between two that can, the later one, as
/// before. `cand` null keeps `cur`.
inline CardVideoSource* preferScreenSource(CardVideoSource* cur, CardVideoSource* cand)
{
    if (!cand) return cur;
    if (!cur || !cur->takesMonitor() || cand->takesMonitor()) return cand;
    return cur;
}

/// The Card Monitor panel (the card's own second monitor) prefers the other
/// way: the card that cannot take the Apple's monitor, whose picture has
/// nowhere else to go. A lone card is shown whatever it is.
inline CardVideoSource* preferPanelSource(CardVideoSource* cur, CardVideoSource* cand)
{
    if (!cand) return cur;
    if (!cur || cur->takesMonitor() || !cand->takesMonitor()) return cand;
    return cur;
}

/// Does the Card Monitor tab offer itself? `prev` / `next` name the panel's
/// card as "<slot>:<catalog key>" ("" = none) on the last frame and this one.
/// A name, not a pointer: every Slot Config apply and profile switch rebuilds
/// every card, and a pointer compare reopened a tab the user had closed.
inline bool shouldOfferCardMonitor(const std::string& prev, const std::string& next)
{
    return !next.empty() && next != prev;
}

} // namespace pom2

#endif // POM2_CARD_VIDEO_SOURCE_H
