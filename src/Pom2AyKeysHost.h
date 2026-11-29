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

// Pom2AyKeysHost — POM2's side of the AY Keyboard (src/aykeys/,
// IAyKeysHost.h is the seam). The window owns the UI, the tunes and the
// instrument; this host gives it a place on POM2's audio bus, the Apple bus
// clock of the profile being emulated, the native file picker and the gzip
// inflater (for .vgz).
//
// The sound is its own audio source, the way the beeper SFX editor's
// preview is (Pom2SfxHost): it needs no CPU time, no card and no running
// machine — a tool that only sounds while the guest runs is half a tool.
// The owner registers `audio()` on the AudioDevice, and unregisters it
// before this object dies.

#ifndef POM2_AY_KEYS_HOST_H
#define POM2_AY_KEYS_HOST_H

#include "AudioSource.h"
#include "aykeys/AyKeysEngine.h"
#include "aykeys/IAyKeysHost.h"

#include <cstdint>
#include <string>
#include <vector>

class EmulationController;

/// The AY Keyboard's audio source: a native stereo source (a two-chip tune
/// sits left / right as on a Mockingboard), rendered by the engine.
class AyKeysAudio final : public AudioSource, public RateAware
{
public:
    aykeys::AyKeysEngine& engine() { return engine_; }

    void fillAudioBuffer(float* output, int frameCount) override;
    bool fillAudioBufferStereo(float* left, float* right, int frameCount) override;
    void setSampleRate(uint32_t hz) override { engine_.setSampleRate(hz); }

private:
    aykeys::AyKeysEngine engine_;
};

class Pom2AyKeysHost final : public aykeys::IAyKeysHost
{
public:
    explicit Pom2AyKeysHost(EmulationController* controller) : controller_(controller) {}

    aykeys::AyKeysEngine& engine() override { return audio_.engine(); }
    double mockingboardClockHz() const override;
    bool pickFilePath(bool forSave, const std::string& title, const std::string& filterDesc,
                      const std::string& extCsv, const std::string& defaultDir,
                      const std::string& defaultName, std::string& outPath) override;
    bool nativeFilePickerAvailable() const override;
    bool gunzip(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) override;

    /// The source to register on the audio bus.
    AyKeysAudio& audio() { return audio_; }

private:
    EmulationController* controller_;
    AyKeysAudio audio_;
};

#endif // POM2_AY_KEYS_HOST_H
