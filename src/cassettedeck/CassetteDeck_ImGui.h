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

// CassetteDeck_ImGui — procedural late-80s consumer cassette deck widget,
// ported from POM1. Draws the chassis, counter window, cassette
// compartment, brand strip and piano-key transport buttons entirely with
// ImDrawList. Owns a small mechanical transport state machine
// (STOP / PLAY / REC / REW / FF + PAUSE overlay) with realistic interlock
// rules: REC alone acts as REC+PLAY, PAUSE only latches on Play/Rec,
// STOP releases everything, REW/FF release PLAY.
//
// Render a snapshot and return ordered actions for the host to apply.

#ifndef POM2_CASSETTE_DECK_IMGUI_H
#define POM2_CASSETTE_DECK_IMGUI_H

#include "imgui.h"

#include <cstdint>
#include <string>

#include <vector>

namespace pom2 {

class CassetteDeck_ImGui {
public:
    enum class Transport {
        Stopped,
        Playing,
        Recording,
        Rewinding,
        FastForwarding,
    };

    struct Command {
        enum Kind { Play, Stop, Pause, Resume, Rewind, Seek, Eject, ClearCapture,
                    Mute, Unmute, Volume };
        Kind kind;
        double value = 0;  // seconds for Seek, linear gain for Volume
    };

    struct FrameResult {
        std::vector<Command> commands;
        std::string statusMessage;
    };

    /// Lock-free snapshot of CassetteDevice state, populated each frame
    /// from the caller (under stateMutex). Avoids holding the device lock
    /// while we redraw 30 widgets and call ImGui per-key.
    struct DeckSnapshot {
        bool   loadedTape           = false;
        bool   playbackActive       = false;
        bool   playbackArmed        = false;
        bool   rewinding            = false;
        bool   audioAvailable       = false;
        bool   playbackPaused       = false;
        bool   audioStreamMode      = false;
        double playbackPositionSec  = 0.0;
        double playbackTotalSec     = 0.0;
        /// Where the tapes are (CassetteDevice::tapePositionSeconds /
        /// recordedSeconds): the counter and the reels follow them.
        double tapePositionSec      = 0.0;
        double recordedSec          = 0.0;
        size_t loadedTransitions    = 0;
        size_t recordedTransitions  = 0;
        float  volume               = 1.0f;
        bool   muted                = false;
        std::string loadedTapePath;
        std::string loadInfo;
    };

    CassetteDeck_ImGui() = default;

    /// Draw the deck inside `title`. Closes the window when `open` flips
    /// to false. Returns user-facing events from this frame.
    FrameResult render(const char* title,
                       bool& open,
                       const DeckSnapshot& snap,
                       float deltaSeconds);

    /// Reset visual state (STOP, counter → 000). Called on hard reset.
    void reset();

    // Tape load/save dialog state (same pattern as DiskController_ImGui).
    // Menu-bar "Load tape…" / "Save tape…" shortcuts flip these directly.
    bool        loadDialogOpen = false;
    bool        saveDialogOpen = false;
    std::string dialogPath;       // the Load modal's
    /// The Save modal's own path, never the loaded tape's: sharing one field
    /// opened Save on the tape just loaded, and one click replaced a WAV or
    /// MP3 rip of a real cassette with the recording (bug hunt 2026-12-20).
    std::string saveDialogPath;
    std::string lastSavedPath;    // the one existing file Save may replace

private:
    Transport transport_   = Transport::Stopped;
    bool      paused_      = false;
    uint32_t  counter_     = 0;
    float     hubAngle_    = 0.0f;
    // The counter reads the tape position (DeckCounter.h): the position its
    // reset button marked as 000, the last one seen, and the tape it is on.
    double    counterResetSec_    = 0.0;
    double    counterPositionSec_ = 0.0;
    double    lastPositionSec_    = -1.0;
    std::string counterTapePath_;
    double    rewEndsAt_   = 0.0;
    double    windHeldSeconds_ = 0.0;   // how long REW or FF has been held
    double    wallClock_   = 0.0;
    float     volume_      = 1.0f;

    void drawChassis      (ImDrawList* dl, ImVec2 p0, float s) const;
    void drawSlimLineBadge(ImDrawList* dl, ImVec2 p0, float s) const;
    enum class LampMode { Off, Armed, Data, Rec };
    void drawCounter      (ImDrawList* dl, ImVec2 p0, float s,
                           const char* resetId, bool& resetClicked,
                           LampMode lamp);
    void drawCassetteWindow(ImDrawList* dl, ImVec2 p0, float s,
                            const DeckSnapshot& snap) const;
    void drawBrandStrip   (ImDrawList* dl, ImVec2 p0, float s) const;
    void drawButtonLabels (ImDrawList* dl, ImVec2 p0, float s) const;
    bool drawPianoKey     (ImDrawList* dl, ImVec2 p0, float s,
                           float cx, float cy, const char* id,
                           const char* glyph, bool engaged, bool disabled,
                           bool* heldOut = nullptr);

    std::string onRecord (FrameResult& out, const DeckSnapshot& snap);
    std::string onPlay   (FrameResult& out, const DeckSnapshot& snap);
    std::string onRewind (FrameResult& out, const DeckSnapshot& snap);
    std::string onFForward(FrameResult& out, const DeckSnapshot& snap);
    std::string onStop   (FrameResult& out);
    std::string onPause  (FrameResult& out);

    bool playKeyEngaged() const {
        return transport_ == Transport::Playing || transport_ == Transport::Recording;
    }
    bool recKeyEngaged()   const { return transport_ == Transport::Recording; }
    bool rewKeyEngaged()   const { return transport_ == Transport::Rewinding; }
    bool ffKeyEngaged()    const { return transport_ == Transport::FastForwarding; }
    bool stopKeyEngaged()  const { return transport_ == Transport::Stopped && !paused_; }
    bool pauseKeyEngaged() const { return paused_; }

    void advanceCounter(const DeckSnapshot& snap);
    void syncWithSnapshot(const DeckSnapshot& snap);
};

} // namespace pom2

#endif // POM2_CASSETTE_DECK_IMGUI_H
