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

#include "Pom2AyKeysHost.h"

#include "CpuClock.h"
#include "EmulationController.h"
#include "NativeFileDialog.h"
#include "ZipMember.h"

#include <algorithm>

void AyKeysAudio::fillAudioBuffer(float* output, int frameCount)
{
    // The mono path (a mixer that does not take the stereo one): render in
    // stack-sized pieces and fold, so the audio thread never allocates.
    constexpr int kChunk = 256;
    float l[kChunk], r[kChunk];
    for (int done = 0; done < frameCount;) {
        const int n = std::min(kChunk, frameCount - done);
        engine_.render(l, r, n);
        for (int i = 0; i < n; ++i) output[done + i] = 0.5f * (l[i] + r[i]);
        done += n;
    }
}

bool AyKeysAudio::fillAudioBufferStereo(float* left, float* right, int frameCount)
{
    engine_.render(left, right, frameCount);
    return true;
}

double Pom2AyKeysHost::mockingboardClockHz() const
{
    // The AY's pin 22 is the slot's phase-0 line: the BUS clock of the
    // profile's video standard, never an accelerated CPU clock
    // (AyPsgSynth.h "Rate model", SlotBusClock.h). CpuClock.h grades the
    // two values. It is the very value EmulationController::setVideoStandard
    // hands a Mockingboard card (`setStandardClock(vt.cpuClockHz)`), so the
    // AY Keyboard's "Mockingboard" target and the card agree to the hertz,
    // and a VGM / YM the card's capture wrote (AyMusicExport, the same bus
    // clock in its header) plays back on that target byte for byte.
    const VideoTiming& timing =
        pom2VideoTiming(controller_ ? controller_->getVideoStandard() : VideoStandard::NTSC);
    return static_cast<double>(timing.cpuClockHz);
}

bool Pom2AyKeysHost::pickFilePath(bool forSave, const std::string& title, const std::string& filterDesc,
                                  const std::string& extCsv, const std::string& defaultDir,
                                  const std::string& defaultName, std::string& outPath)
{
    (void)filterDesc;
    return pom2::nativeFileDialog(forSave, title, extCsv, defaultDir, defaultName, outPath) ==
           pom2::FileDialogResult::Selected;
}

bool Pom2AyKeysHost::nativeFilePickerAvailable() const { return pom2::nativeFileDialogAvailable(); }

bool Pom2AyKeysHost::gunzip(const std::vector<uint8_t>& in, std::vector<uint8_t>& out)
{
    // The same inflater a .gz disk image goes through (MediaSource.h). An AY
    // tune past 32 MB inflated is not a tune.
    std::string err;
    return pom2::gunzip(in, out, err, 32u * 1024u * 1024u);
}
