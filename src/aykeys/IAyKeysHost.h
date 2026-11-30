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

// IAyKeysHost — the one seam between the AY Keyboard (aykeys/, host-
// agnostic: ImGui + the standard library + POM2's self-contained
// AyPsgSynth.h) and the emulator that shows it. Same shape as
// sfxbeep/ISfxHost.
//
// The window owns the UI, the tune loading and the keyboard's instrument.
// The host owns three things the window cannot know: where the sound goes
// (it registers the engine on its mixer), the Apple bus clock of the
// machine it emulates (the "Mockingboard" target clock, the default; Atari
// ST and Spectrum are fixed — AyTimeline.h — and "As written" is the
// tune's own), and the file system's
// native picker and gzip inflater.

#ifndef AYKEYS_I_AY_KEYS_HOST_H
#define AYKEYS_I_AY_KEYS_HOST_H

#include <cstdint>
#include <string>
#include <vector>

namespace aykeys {

class AyKeysEngine;

class IAyKeysHost {
public:
    virtual ~IAyKeysHost() = default;

    /// The engine the host renders on its audio thread. It must outlive the
    /// window, and the host must stop calling its `render` before it dies.
    virtual AyKeysEngine& engine() = 0;

    /// The clock a Mockingboard's AY runs at on the machine being emulated
    /// right now: the Apple bus clock (NTSC or PAL), never an accelerated
    /// CPU clock. Read every frame, so a profile switch is followed.
    virtual double mockingboardClockHz() const = 0;

    /// Native OS file picker (same contract as sfxbeep::ISfxHost). Default:
    /// none — the window then asks for a path itself.
    virtual bool pickFilePath(bool /*forSave*/, const std::string& /*title*/,
                              const std::string& /*filterDesc*/, const std::string& /*extCsv*/,
                              const std::string& /*defaultDir*/, const std::string& /*defaultName*/,
                              std::string& /*outPath*/)
    {
        return false;
    }

    /// True when pickFilePath() can show a picker, so its false is a Cancel.
    virtual bool nativeFilePickerAvailable() const { return false; }

    /// Inflate a gzip stream (a .vgz). Default: cannot — the window then
    /// refuses a .vgz by name instead of calling it corrupt.
    virtual bool gunzip(const std::vector<uint8_t>& /*in*/, std::vector<uint8_t>& /*out*/)
    {
        return false;
    }
};

}  // namespace aykeys

#endif  // AYKEYS_I_AY_KEYS_HOST_H
