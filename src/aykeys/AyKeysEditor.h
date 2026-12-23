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

// AyKeysEditor — the AY Keyboard window body (ImGui): a piano that plays an
// AY-3-8910 with a few synthesiser controls, and a player for PT3 / VGM /
// YM tunes, both through the private chips of AyKeysEngine. A developer
// window: the fourteen registers each chip receives are shown live, frame
// by frame, and the notes they make light up on the piano in their
// channel's colour.
//
// It is drawn as one instrument — the front panel of an early-1980s
// synthesiser, sections of buttons and knobs over a keyboard — with the
// primitives of AySynthPanel.h. This file decides which control goes where
// and what it does; how a knob or a key looks is the panel's business.
//
// The piano: white keys with the black ones overlaid, mouse press and
// glissando, two PC keyboard rows as two octaves (QWERTY or AZERTY), an
// octave shift, a panic button.
//
// The caller wraps render() in ImGui::Begin/End. When the window is not
// rendered (closed, collapsed) the caller calls onWindowHidden(), so the
// keyboard grab is dropped and no note hangs.

#ifndef AYKEYS_AY_KEYS_EDITOR_H
#define AYKEYS_AY_KEYS_EDITOR_H

#include "aykeys/AyKeysEngine.h"
#include "aykeys/AyKeysVoice.h"
#include "aykeys/IAyKeysHost.h"

#include "imgui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aykeys {

class AyKeysEditor {
public:
    explicit AyKeysEditor(IAyKeysHost* host);

    /// Draw the window body (caller wraps in Begin/End).
    void render();

    /// True while the window grabs the PC keyboard for the piano (focused,
    /// no text field active): the host must then keep those keys from the
    /// emulated machine. Valid after render(); reflects the last frame.
    bool wantsKeyboard() const { return kbdActive_; }

    /// The window is not being rendered this frame: drop the keyboard grab
    /// and silence any held note.
    void onWindowHidden();

    /// The window was CLOSED (not merely a hidden tab): onWindowHidden, and
    /// the tune pauses. Cheap to call every frame while closed.
    void onWindowClosed();

    /// Load a tune from a file (a picked path, a typed one, a dropped file).
    /// The status line says what happened; true when it plays.
    bool loadFile(const std::string& path);
    /// The same with the bytes already read (a file on an emulated disk, from
    /// Disk Commander); `name` is what the window calls the tune.
    bool loadBytes(const std::vector<uint8_t>& bytes, const std::string& name);

    /// What the last load said (the window shows it; a host may repeat it).
    const std::string& status() const { return status_; }

private:
    // The panel's sections: `origin` / `inner` are the rectangle each has
    // for its controls (AySynthPanel.h beginSection).
    void renderPanel();
    void sectionDisplay(ImVec2 origin, ImVec2 inner);
    void sectionPlayer(ImVec2 origin, ImVec2 inner);
    void sectionChip(ImVec2 origin, ImVec2 inner);
    void sectionClock(ImVec2 origin, ImVec2 inner);
    void sectionVoice(ImVec2 origin, ImVec2 inner);
    void sectionSound(ImVec2 origin, ImVec2 inner);
    void sectionKeyboard(ImVec2 origin, ImVec2 inner);
    void sectionMonitor(ImVec2 origin, ImVec2 inner, unsigned groups);
    void sectionRegisters(ImVec2 origin, ImVec2 inner);
    void sectionInfo(ImVec2 origin, ImVec2 inner);
    void renderKeyboard(float width, float whiteHeight);
    void setStatus(std::string text, bool error);
    void handlePcKeys();
    void pressPiano(int note);
    void releasePiano();
    void panic();
    void sendKeyRegisters(bool writeR13);
    void applyClock();
    double chipClock() const;
    void doLoad();
    void renderLoadPrompt();

    IAyKeysHost*  host_;
    AyKeysEngine& engine_;
    Instrument    inst_;
    uint8_t       keyRegs_[14] = {};    // the keyboard chip, UI-side mirror
    int           keyChannel_ = 0;      // channel the held note sounds on
    int           octave_ = 3;          // the PC keys' lower octave
    bool          azerty_ = false;
    bool          voicing8913_ = false;
    // The chips' clock: a TARGET the user picks, whatever the tune; a tune is
    // rescaled from its own (source) clock to it (AyKeysVoice.h). Kept for
    // the session (not saved): a newly opened tune plays on the target in
    // force, the Mockingboard until the user picks another.
    ChipTarget    target_ = kDefaultChipTarget;
    bool          loop_ = true;
    bool          voicingSynced_ = false;   // took the cards' voicing once
    bool          rendered_ = false;        // drawn since the last close
    double        appliedClock_ = 0.0;
    uint32_t      seekTick_ = 0;            // last position asked for in a drag

    /// What this frame's controls changed in the instrument, applied to a
    /// held note once the panel is drawn.
    struct InstrumentEdit {
        bool changed = false;       // any control
        bool shape = false;         // the envelope shape: R13 is written
        bool envToggled = false;    // the envelope switch
    };
    InstrumentEdit edit_;

    int  heldNote_  = -1;               // sounding on the keyboard chip
    bool pianoDown_ = false;            // mouse held on the piano
    bool kbdActive_ = false;            // grabbing the PC keyboard
    int  kbdNote_   = -1;               // held through the PC keyboard

    std::string status_;
    bool        statusError_ = false;       // the last load failed
    double      statusAt_ = 0.0;            // ImGui time it was set
    double      titleAt_ = 0.0;             // ImGui time the title last changed
    float       panelNeed_ = 0.0f;          // height the panel's sections took last frame
    std::string tuneName_;
    bool loadPromptOpen_ = false;
    char loadPath_[512] = {};
};

}  // namespace aykeys

#endif  // AYKEYS_AY_KEYS_EDITOR_H
