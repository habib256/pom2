// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// ssi263_rom_refresh — the SSI 263 parameter ROM arriving AFTER start-up.
//
// Until 2026-11-29 `roms/ssi263a.bin` was looked for once per process
// (`static ssiRomTried` in AudioCoordinator::restore) and `ssi263_voice=auto`
// resolved only then: a dump imported from ROM Status, or dropped on the
// window, stayed unusable — the Mixer greyed "Chip model" with "Needs
// roms/ssi263a.bin" while the file was there — until a restart. The fix is
// `Ssi263::refreshVoice`, which every import / rescan path now calls.
//
// The real dump is not in the repository, so this test makes a 2 KiB image
// (a made-up vowel row + zeros) and hands its own SHA-256 to the gate. Its
// own executable: the parameter table is process-wide and is installed once,
// so it cannot share a process with ssi263_native's "no ROM" half.
//
// Fails before the fix: `Ssi263::refreshVoice` did not exist (the build
// breaks), and with restore's one-shot path a second look never happened.

#include "TestTempPath.h"
#include "Sha256.h"
#include "Ssi263.h"
#include "Ssi263Native.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using pom2::Ssi263;
using pom2::Ssi263NativeVoice;

namespace {

std::vector<std::uint8_t> makeImage()
{
    std::vector<std::uint8_t> image(Ssi263NativeVoice::kImageBytes, 0);
    // The same made-up row ssi263_native drives (phoneme $0E): voices
    // something, and is not the chip's.
    const std::uint8_t row[8] = {0xF0, 0x31, 0x0E, 0xB0, 0x00, 0xF0, 0x00, 0x00};
    std::memcpy(&image[8 * 0x0E], row, sizeof(row));
    return image;
}

void speak(Ssi263& chip)
{
    chip.write(Ssi263::REG_INFLECT, 0x51);
    chip.write(Ssi263::REG_RATEINF, 0xA8);
    chip.write(Ssi263::REG_FILFREQ, 0xE7);
    chip.write(Ssi263::REG_DURPHON, static_cast<std::uint8_t>(0x80 | 0x0E));
    chip.write(Ssi263::REG_CTTRAMP, 0x5C);
}

std::vector<float> render(Ssi263& chip, std::size_t n)
{
    std::vector<float> out(n, 0.0f);
    chip.fillAudio(out.data(), static_cast<int>(out.size()), 44100);
    return out;
}

double rms(const std::vector<float>& x)
{
    double s = 0;
    for (float v : x) s += static_cast<double>(v) * v;
    return std::sqrt(s / static_cast<double>(x.size()));
}

}  // namespace

int main()
{
    std::printf("ssi263_rom_refresh\n");
    const auto image = makeImage();
    const std::string sha = pom2::sha256Hex(image.data(), image.size());

    namespace fs = std::filesystem;
    const fs::path dir = pom2test::tempDir() / "pom2_ssi263_rom_refresh";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path rom = dir / "ssi263a.bin";

    // ── Start-up without the dump: "auto" is the recordings. ──────────────
    assert(!Ssi263::nativeAvailable());
    auto r = Ssi263::refreshVoice(std::string(), "auto", sha.c_str());
    assert(!r.available && !r.newlyInstalled);
    assert(Ssi263::voice() == Ssi263::Voice::Recorded);

    // A chip that is already speaking — the machine runs while the user
    // imports the dump.
    Ssi263 live;
    live.reset();
    speak(live);
    const auto before = render(live, 4096);
    assert(rms(before) > 0.01);                     // the recordings speak

    // A file that is not the image: refused, nothing changes.
    {
        std::ofstream(rom, std::ios::binary).write("not a rom", 9);
        r = Ssi263::refreshVoice(rom.string(), "auto", sha.c_str());
        assert(!r.available && !r.newlyInstalled && !r.error.empty());
        assert(Ssi263::voice() == Ssi263::Voice::Recorded);
    }

    // ── The import lands: the same call takes it, live. ───────────────────
    {
        std::ofstream f(rom, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(image.data()),
                static_cast<std::streamsize>(image.size()));
    }
    // An explicit "recorded" is the listener's choice: the table installs,
    // the voice stays.
    r = Ssi263::refreshVoice(rom.string(), "recorded", sha.c_str());
    assert(r.available && r.newlyInstalled && r.error.empty());
    assert(Ssi263::nativeAvailable());              // the Mixer un-greys "Chip model"
    assert(Ssi263::voice() == Ssi263::Voice::Recorded);
    // "auto" re-resolves to the chip model at once — no restart.
    r = Ssi263::refreshVoice(rom.string(), "auto", sha.c_str());
    assert(r.available && !r.newlyInstalled);       // installed once, kept
    assert(Ssi263::voice() == Ssi263::Voice::Native);
    assert(Ssi263::effectiveVoice() == Ssi263::Voice::Native);

    // The chip created BEFORE the import re-primes its model from its
    // registers on the next buffer and reads the new table there: it sounds
    // exactly like a chip built after the import from the same writes.
    // (Its model was reset with no table; without the `nativeStale_`
    // re-prime it would render silence.)
    {
        const auto afterLive = render(live, 4096);
        Ssi263 fresh;
        fresh.reset();
        speak(fresh);
        const auto afterFresh = render(fresh, 4096);
        assert(rms(afterFresh) > 1e-4);
        assert(afterLive == afterFresh);
        assert(afterLive != before);                // the voice really changed
    }

    // A second refresh with ANOTHER file does not swap the table under a
    // render: the first one stays (installParameterRom is one-shot).
    {
        const std::uint8_t* table = Ssi263NativeVoice::parameterTable();
        r = Ssi263::refreshVoice((dir / "absent.bin").string(), "auto", sha.c_str());
        assert(r.available && !r.newlyInstalled);
        assert(Ssi263NativeVoice::parameterTable() == table);
    }

    Ssi263::setVoice(Ssi263::Voice::Recorded);
    fs::remove_all(dir, ec);
    std::printf("PASS\n");
    return 0;
}
