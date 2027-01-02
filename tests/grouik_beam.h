// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#include "BeamPosition.h"
#include <algorithm>
#include <array>
#include <memory>

inline int grouikBeam()
{
    using Kind = Memory::VideoEventKind;
    using Event = Memory::VideoEvent;
    using State = Memory::DisplayState;
    int count = 0, failures = 0;
    const auto report = [&](bool ok, const char* name, int lines, int v, int h) {
        std::printf("%03d %s %s %d lines V%d H%d\n", ++count, ok ? "PASS" : "FAIL",
                    name, lines, v, h);
        failures += !ok;
    };
    const std::array<bool, 40> blank{};
    struct Toggle {
        const char* name;
        uint16_t address;
        Kind kind;
        bool State::*field;
        bool value;
    };
    const Toggle changes[] = {
        {"page", SET_PAGE2, Kind::Page2, &State::page2, true},
        {"text", 0xc051, Kind::TextMode, &State::textMode, true},
        {"mixed", 0xc053, Kind::MixedMode, &State::mixedMode, true},
        {"lores", 0xc056, Kind::HiRes, &State::hiRes, false}
    };
    for (auto standard : {VideoStandard::NTSC, VideoStandard::PAL}) {
        const int lines = pom2VideoTiming(standard).scanlinesPerFrame;
        const uint64_t frame = 65u * lines;
        const auto machine = [&] {
            auto mem = std::make_unique<Memory>();
            mem->setVideoStandard(standard);
            hgrPage1(*mem);
            mem->setCycleCounter(0);
            mem->setBeamView(true);
            advanceTo(*mem, 2 * frame);
            return mem;
        };
        // One real switch at H0 on the preceding line. At V159 only
        // the join between the new and old pictures changes the state.
        for (const auto& change : changes) {
            auto mem = machine();
            advanceTo(*mem, 2 * frame + 158 * 65);
            mem->memRead(change.address);
            for (int h : {23, 24, 25, 44, 63}) {
                const auto now = 2 * frame + 159 * 65 + h;
                advanceTo(*mem, now);
                const auto f = mem->displayFrame(true);
                const auto join = std::find_if(f.events.begin(), f.events.end(), [&](const Event& e) {
                    return e.emuCycle == now && e.kind == change.kind && e.pc == Event::kComposite;
                });
                bool ok = join != f.events.end() && f.at(158, 39).*change.field == change.value;
                if (ok) {
                    const int cut = Apple2Display::eventByteColumn(*join, standard, false);
                    for (int c = 0; c < 40; ++c)
                        ok &= f.at(159, c).*change.field == (c < cut ? change.value : !change.value);
                }
                report(ok && !f.splitInside(159) && f.splitColumns(159) == blank &&
                       f.splitColumns(-1) == blank, change.name, lines, 159, h);
            }
        }

        // Raw VBL coordinates must survive publication. None of those
        // switches can split a visible picture row.
        for (int v : {192, 193, lines - 2, lines - 1})
        for (int h : {0, 24, 25, 44, 64}) {
            auto mem = machine();
            const auto cycle = 2 * frame + v * 65 + h;
            advanceTo(*mem, cycle);
            mem->memRead(SET_PAGE2);
            const auto verify = [&](const Memory::DisplayFrame& f) {
                int found = 0;
                for (const auto& e : f.events) {
                    if (e.kind != Kind::Page2 || e.pc == Event::kComposite) continue;
                    const auto pos = pom2::beamPositionAt(e.emuCycle, standard);
                    if (e.emuCycle != cycle || !pos.vbl || pos.line != v || pos.h != h ||
                        pos.column != -1 || pos.hbl != (h < 25)) return false;
                    ++found;
                }
                return found == 1 && !f.splitInside(v) && f.splitColumns(v) == blank &&
                       f.splitColumns(-1) == blank && !f.at(191, 39).page2;
            };
            const bool live = verify(mem->displayFrame(true));
            advanceTo(*mem, 3 * frame + 1);
            mem->setBeamView(false);
            report(live && verify(mem->displayFrame(true)), "VBL", lines, v, h);
        }

        // The seam itself can change 80COL. A real AN3 access after it
        // must still use that state for its painter delay, even without a PC.
        for (bool wide : {false, true})
        for (int h : {26, 27, 38, 55, 64}) {
            Memory::DisplayFrame f{};
            f.start.eightyCol = !wide;
            const auto base = frame + 160 * 65;
            f.events.push_back({base + 25, 160, Kind::EightyCol, wide, Event::kComposite});
            f.events.push_back({base + h, 160, Kind::An3, true, Event::kNoPc});
            const int c = Apple2Display::eventByteColumn(f.events.back(), standard, wide);
            auto expected = blank;
            if (c > 0 && c < 40) expected[c] = true;
            report(f.splitColumns(160) == expected && f.splitColumns(-1) == expected &&
                   f.splitInside(160) == (expected != blank) && f.at(160, 1).eightyCol == wide,
                   wide ? "AN3 wide" : "AN3 narrow", lines, 160, h);
        }
    }
    return failures || count != 100;
}
