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

// The SDK's display options: which CPU renderer renderFrame() runs, and the
// two settings of a PAL //e's monitor (the application's CRT Settings ▸
// Monitor). Split from Pom2Core.cpp (file-size rule R0, docs/decisions/
// project-scope.md); same Core::Impl (Pom2CoreImpl.h).

#include "Pom2CoreImpl.h"

#include "Apple2Display.h"
#include "BurstMonitor.h"

namespace pom2 {

namespace {
struct DisplayModeMap {
    DisplayMode mode;
    Apple2Display::HiResMode hiRes;
    Apple2Display::AppleWinSubMode sub;
};
using HR = Apple2Display::HiResMode;
using AW = Apple2Display::AppleWinSubMode;
constexpr DisplayModeMap kDisplayModes[] = {
    {DisplayMode::Composite,             HR::ColorNTSC,           AW::Tv},
    {DisplayMode::CompositeMedium,       HR::ColorCompMedium,     AW::Tv},
    {DisplayMode::CompositeSharp,        HR::ColorComp4Bit,       AW::Tv},
    {DisplayMode::CompositeOpenEmulator, HR::ColorCompositeOECpu, AW::Tv},
    {DisplayMode::AppleWinMonitor,       HR::ColorAppleWin,       AW::Monitor},
    {DisplayMode::AppleWinTv,            HR::ColorAppleWin,       AW::Tv},
    {DisplayMode::AppleWinIdealized,     HR::ColorAppleWin,       AW::Idealized},
    {DisplayMode::MonoWhite,             HR::MonoWhite,           AW::Tv},
    {DisplayMode::MonoGreen,             HR::MonoGreen,           AW::Tv},
    {DisplayMode::MonoAmber,             HR::MonoAmber,           AW::Tv},
    {DisplayMode::Rgb,                   HR::ChatMauveRGB,        AW::Tv},
};

// The public enum and the renderer's are two lists of the same monitors; one
// order, so the conversion is a cast both ways.
static_assert(static_cast<int>(PalMonitorModel::JvcTm1010pn) ==
              static_cast<int>(pom2::PalMonitor::JvcTm1010pn));
static_assert(static_cast<int>(PalMonitorModel::PhilipsCm8802) ==
              static_cast<int>(pom2::PalMonitor::PhilipsCm8802));
static_assert(pom2::kPalMonitorCount == 2, "a new PAL monitor needs a PalMonitorModel");
} // namespace

bool Core::setDisplayMode(DisplayMode mode)
{
    for (const auto& entry : kDisplayModes) {
        if (entry.mode != mode) continue;
        if (mode == DisplayMode::Rgb && !impl_->rgbCard) {
            impl_->error = "The RGB monitor needs an RGB card";
            return false;
        }
        impl_->display.setAppleWinSubMode(entry.sub);
        impl_->display.setHiResMode(entry.hiRes);
        impl_->error.clear();
        return true;
    }
    impl_->error = "Unknown display mode";
    return false;
}

DisplayMode Core::displayMode() const
{
    const auto hiRes = impl_->display.getHiResMode();
    const auto sub = impl_->display.getAppleWinSubMode();
    for (const auto& entry : kDisplayModes)
        if (entry.hiRes == hiRes && (hiRes != HR::ColorAppleWin || entry.sub == sub))
            return entry.mode;
    return DisplayMode::Composite;
}

void Core::setPalMonitor(PalMonitorModel model)
{
    // Apple2Display takes the integer and maps anything but the Philips to
    // the JVC, so a value past the last model is the default.
    impl_->display.setPalMonitor(static_cast<int>(model));
}

PalMonitorModel Core::palMonitor() const
{
    return static_cast<PalMonitorModel>(impl_->display.palMonitor());
}

void Core::setCrossColour(float amount)
{
    impl_->display.setCrossColour(amount);   // clamps to [0, 1], a NaN to 0
}

float Core::crossColour() const
{
    return impl_->display.crossColour();
}

} // namespace pom2
