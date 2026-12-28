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

// musicsystem_probe — boots a real disk on a 64 KB ][+ with the Mountain
// Computer MusicSystem in slots 4-5 (--slot moves it) and a Disk II in slot
// 6, types what it is told to, and reports what the pair did: the screen, the
// time the DMA was on, the levels, and a stereo WAV under probeOutDir(). A
// manual check: it asserts nothing, and no disk for it is in the repository
// (archive.org flux_reads_january_2023, "MusicSystem - System 1.a2r";
// alphaplus_202401).
//
//   musicsystem_probe <disk> [--disk2 PATH] [--slot N] [--seconds N]
//                     [--type SEC:TEXT]... [--out DIR]
//
// TEXT takes \r for RETURN, \e for ESC. Copies of the disks are booted.

#include "DiskIICard.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "MountainMusicSystem.h"
#include "ProbeOutDir.h"
#include "SlotBus.h"
#include "SystemProfile.h"
#include "Utf8Args.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string screenText(const uint8_t* ram)
{
    std::string out;
    for (int row = 0; row < 24; ++row) {
        const int base = 0x400 + (row & 7) * 0x80 + (row >> 3) * 0x28;
        std::string line;
        for (int col = 0; col < 40; ++col) {
            const char c = static_cast<char>(ram[base + col] & 0x7F);
            line.push_back((c >= 0x20 && c < 0x7F) ? c : ' ');
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        out += line + "\n";
    }
    return out;
}

std::string unescape(const std::string& s)
{
    std::string o;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == 'r' || s[i + 1] == 'e'))
            o.push_back(s[++i] == 'r' ? '\r' : '\x1B');
        else o.push_back(s[i]);
    }
    return o;
}

void writeWav(const fs::path& path, const std::vector<float>& s, uint32_t rate)
{
    std::ofstream f(path, std::ios::binary);
    auto put = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) f.put(static_cast<char>(v >> (8 * i))); };
    const auto bytes = static_cast<uint32_t>(s.size() * 2);
    f.write("RIFF", 4); put(36 + bytes, 4); f.write("WAVEfmt ", 8);
    put(16, 4); put(1, 2); put(2, 2); put(rate, 4); put(rate * 4, 4); put(4, 2); put(16, 2);
    f.write("data", 4); put(bytes, 4);
    for (float v : s)
        put(static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767))), 2);
}

} // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <disk> [--disk2 PATH] [--slot N] [--seconds N] [--type SEC:TEXT]... [--out DIR]\n", argv[0]);
        return 1;
    }
    std::string disks[2] = { argv[1], {} }, outArg;
    double seconds = 40;
    int slot = 4;
    std::vector<std::pair<double, std::string>> typed;
    for (int i = 2; i + 1 < argc; i += 2) {
        const std::string a = argv[i], v = argv[i + 1];
        if (a == "--disk2") disks[1] = v;
        else if (a == "--slot") slot = std::clamp(std::atoi(v.c_str()), 1, 4);
        else if (a == "--seconds") seconds = std::atof(v.c_str());
        else if (a == "--out") outArg = v;
        else if (a == "--type" && v.find(':') != std::string::npos)
            typed.emplace_back(std::atof(v.c_str()), unescape(v.substr(v.find(':') + 1)));
    }
    const fs::path outDir = pom2::fsPath(pom2test::probeOutDir(outArg));

    const auto& cfg = pom2::profileConfig(pom2::SystemProfile::AppleIIPlus);
    EmulationController c(AudioDevice::OutputMode::Offline);
    c.cpu().setCpuMode(cfg.defaultCpu);
    c.memory().setIIEMode(cfg.iieMode);
    if (!c.memory().loadAppleIIRom("roms/apple2p.rom")) {
        std::fprintf(stderr, "no roms/apple2p.rom: run from the repository root\n");
        return 1;
    }
    auto drive = std::make_unique<DiskIICard>();
    drive->setCpu(&c.cpu());
    drive->loadBootRom("roms/disk2.rom");
    for (int d = 0; d < 2; ++d) {
        if (disks[d].empty()) continue;
        const fs::path from = pom2::fsPath(disks[d]);
        const fs::path copy = outDir / ("musicsystem_drive" + std::to_string(d + 1) + from.extension().string());
        std::error_code ec;
        fs::copy_file(from, copy, fs::copy_options::overwrite_existing, ec);
        if (ec || !drive->insertDisk(d, pom2::utf8(copy))) {
            std::fprintf(stderr, "cannot mount %s: %s\n", disks[d].c_str(), drive->getLastError().c_str());
            return 1;
        }
    }
    constexpr uint32_t kRate = 44100;
    auto one = std::make_unique<pom2::MusicSystemCard1>();
    auto two = std::make_unique<pom2::MusicSystemCard2>();
    pom2::MusicSystemCard1* card = one.get();
    one->setMemory(&c.memory());
    one->setSampleRate(kRate);
    two->setMemory(&c.memory());
    auto& bus = c.memory().slotBus();
    bus.plug(6, std::move(drive));
    bus.plug(slot, std::move(one));
    bus.plug(slot + 1, std::move(two));
    c.setVideoStandard(cfg.videoStandard);
    c.coldBoot();

    const double frameSeconds = 17030.0 / 1022727.0;
    std::vector<float> audio;
    double owed = 0, on = 0, peak = 0, sum = 0;
    std::size_t next = 0;
    std::string keys;
    int frame = 0;
    c.setMode(EmulationController::Mode::Running);
    for (double now = 0; now < seconds; now += frameSeconds) {
        while (next < typed.size() && typed[next].first <= now) {
            const auto& t = typed[next++].second;
            std::printf("[%.1fs] before typing \"%s\":\n%s\n", now, t.c_str(), screenText(c.memory().data()).c_str());
            keys += t;
        }
        // One key every 15 frames: the Music Player redraws between two reads
        // of the keyboard and loses what comes faster.
        if (++frame % 15 == 0 && !keys.empty()) {
            c.memory().pasteKeyStream(keys.c_str(), 1);
            keys.erase(0, 1);
        }
        c.tickFrame();
        if (card->dmaOn()) on += frameSeconds;
        owed += kRate * frameSeconds;
        const int n = static_cast<int>(owed);
        owed -= n;
        std::vector<float> l(static_cast<std::size_t>(n)), r(static_cast<std::size_t>(n));
        card->audio().fillAudioBufferStereo(l.data(), r.data(), n);
        for (int i = 0; i < n; ++i) {
            const float a = l[static_cast<std::size_t>(i)], b = r[static_cast<std::size_t>(i)];
            peak = std::max({ peak, std::fabs(double(a)), std::fabs(double(b)) });
            sum += double(a) * a + double(b) * b;
            audio.push_back(a);
            audio.push_back(b);
        }
    }
    c.setMode(EmulationController::Mode::Stopped);
    const fs::path wav = outDir / "musicsystem.wav";
    writeWav(wav, audio, kRate);
    std::printf("%s\nPC=$%04X, DMA on %.1f s of %.0f s, interrupts %s, volume %d, peak %.3f, rms %.4f\nWAV: %s\n",
                screenText(c.memory().data()).c_str(), c.cpu().getProgramCounter(), on, seconds,
                card->interruptsOn() ? "on" : "off", card->overallVolume(), peak,
                audio.empty() ? 0.0 : std::sqrt(sum / double(audio.size())), pom2::utf8(wav).c_str());
    return 0;
}
