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

#include "Pom2SfxHost.h"

#include "CpuClock.h"
#include "EmulationController.h"
#include "NativeFileDialog.h"
#include "sfxbeep/SfxPulse.h"

void Pom2SfxHost::previewSfx(const std::vector<sfxbeep::Step>& steps)
{
    // The pitch a program will make: the routine's cycle counts at THIS
    // machine's clock (PAL and NTSC differ by 0.7 %).
    const VideoTiming& timing =
        pom2VideoTiming(controller_ ? controller_->getVideoStandard() : VideoStandard::NTSC);
    audio_.play(sfxbeep::sfxToPulses(steps), static_cast<double>(timing.cpuClockHz));
}

void Pom2SfxHost::stopPreview() { audio_.stop(); }

bool Pom2SfxHost::pickFilePath(bool forSave, const std::string& title, const std::string& filterDesc,
                               const std::string& extCsv, const std::string& defaultDir,
                               const std::string& defaultName, std::string& outPath)
{
    (void)filterDesc;
    return pom2::nativeFileDialog(forSave, title, extCsv, defaultDir, defaultName, outPath) ==
           pom2::FileDialogResult::Selected;
}

bool Pom2SfxHost::nativeFilePickerAvailable() const { return pom2::nativeFileDialogAvailable(); }
