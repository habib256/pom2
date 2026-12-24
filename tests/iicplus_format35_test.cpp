// SPDX-License-Identifier: GPL-3.0-or-later
//
// The genuine //c Plus ROM formats a 3.5" disk: SmartPort FORMAT ($C50D, unit
// 1) called by a boot block, on an 800K block image, a WOZ and a MOOF.
//
// The ROM writes each track in one go longer than a turn and checks it at
// once ([C] roms/apple2cp.rom bank 1, $E1E1 and $ECCF). Until 2026-12-24 a
// block image mixed the two laps and kept its nominal cell count, so the call
// ended in $27 with the first blocks already wiped.
//
// Then the same call cut half way, by an eject and by a power-off: the file
// that is saved holds whole blocks, each one old or formatted.

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"
#include "Woz35Fixture.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace {

enum class Cut { None, Eject, PowerOff };

std::vector<uint8_t> contents()
{
    std::vector<uint8_t> bytes(819200);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(((i >> 9) ^ i ^ 0x5B) | 1);
    const uint8_t code[] = {
        0x01, 0x78,                         // SEI
        0x20, 0x0D, 0xC5, 0x03, 0x20, 0x08, // JSR $C50D, FORMAT, list at $0820
        0x8D, 0x10, 0x03,                   // STA $0310
        0xA9, 0x99, 0x8D, 0x12, 0x03,       // $0312 = $99: done
        0x4C, 0x10, 0x08,                   // JMP *
    };
    std::fill(bytes.begin(), bytes.begin() + 512, 0);
    std::copy(std::begin(code), std::end(code), bytes.begin());
    bytes[0x20] = 1; bytes[0x21] = 1;       // one parameter, unit 1
    return bytes;
}

std::vector<uint8_t> captured(const std::vector<uint8_t>& bytes, bool moof)
{
    std::vector<std::vector<uint8_t>> tracks(160);
    for (int t = 0; t < 80; ++t)
        for (int h = 0; h < 2; ++h)
            tracks[size_t(t * 2 + h)] = pom2::test::encodeTrack(
                t, h, bytes.data() + size_t(pom2::test::blockIndex(t, h, 0)) * 512);
    auto file = pom2::test::buildWoz(tracks);
    if (moof) {
        std::memcpy(file.data(), "MOOF\xFF\x0A\x0D\x0A", 8);
        file[20] = 1; file[24] = 16;
    }
    return file;
}

int run(const char* kind, Cut cut)
{
    const auto old = contents();
    const bool block = !std::strcmp(kind, "po");
    const auto path = pom2::test::writeTemp(("pom2-format35." + std::string(kind)).c_str(),
                                            block ? old : captured(old, !std::strcmp(kind, "moof")));
    Memory mem;
    M6502  cpu(&mem);
    mem.setCpu(&cpu);
    pom2::IWMDevice    iwm;
    pom2::SmartPortHub hub;
    pom2::Disk35Image  img, ext;
    pom2::Sony35Drive  drv, drvExt;
    drv.setImage(&img);
    drvExt.setImage(&ext);
    hub.attach(&iwm);
    hub.setSony35(&drv, &drvExt);
    mem.setIWM(&iwm);
    mem.setSmartPortHub(&hub);
    auto diskII = std::make_unique<DiskIICard>(6);
    diskII->setIWM(&iwm);
    mem.slotBus().plug(6, std::move(diskII));
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (!mem.loadAppleIIRom(pom2::findResource("roms/apple2cp.rom").c_str(), true) ||
        !img.loadFile(path.string())) { std::printf("FAIL %s: setup\n", kind); return 1; }
    img.setWriteBackEnabled(true);
    drv.notifyMediaChange();
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    const auto save = [&](pom2::Disk35Image& disk) {
        auto pending = disk.takeWriteBack();
        std::string error;
        return pending.valid && pom2::Disk35Image::commitWriteBack(std::move(pending), error);
    };

    const uint64_t epoch = pom2::mediaWriteEpoch().load();
    const uint8_t* ram = mem.data();
    long total = 0;
    while (total < 120'000'000 && ram[0x0312] != 0x99 && (cut == Cut::None || drv.track() < 30)) {
        total += cpu.run(4096);
        iwm.tick(mem.getCycleCounter());
    }
    if (cut != Cut::None) {
        // Somewhere inside track 30's write.
        total += cpu.run(90'000);
        if (cut == Cut::PowerOff) { iwm.reset(); drv.reset(true); }
        if (!save(img)) { std::printf("FAIL %s: the cut format was not saved\n", kind); return 1; }
        img.eject();
        drv.notifyMediaChange();
        if (cut == Cut::Eject) {
            // The ROM goes on, on an empty drive: an error, nothing written.
            for (long more = 0; more < 60'000'000 && ram[0x0312] != 0x99; ) {
                more += cpu.run(4096);
                iwm.tick(mem.getCycleCounter());
            }
            if (ram[0x0312] != 0x99 || ram[0x0310] == 0) {
                std::printf("FAIL %s: ejected during FORMAT, A=%02X\n", kind, ram[0x0310]);
                return 1;
            }
        }
    } else {
        if (ram[0x0312] != 0x99 || ram[0x0310] != 0) {
            std::printf("FAIL %s: FORMAT answers A=%02X, track %d\n", kind, ram[0x0310], drv.track());
            return 1;
        }
        if (!save(img)) { std::printf("FAIL %s: the formatted disk was not saved\n", kind); return 1; }
    }
    if (pom2::mediaWriteEpoch().load() == epoch) {
        std::printf("FAIL %s: a rewind could cross the format\n", kind);
        return 1;
    }

    pom2::Disk35Image saved;
    if (!saved.loadFile(path.string())) { std::printf("FAIL %s: the saved file does not load\n", kind); return 1; }
    int blank = 0, kept = 0;
    for (uint32_t b = 0; b < 1600; ++b) {
        std::array<uint8_t, 512> got{};
        if (!saved.readBlock(b, got.data())) return 1;
        if (std::all_of(got.begin(), got.end(), [](uint8_t v) { return v == 0; })) ++blank;
        else if (!std::memcmp(got.data(), old.data() + size_t(b) * 512, 512)) ++kept;
        else { std::printf("FAIL %s: block %u is half formatted\n", kind, b); return 1; }
    }
    std::printf("%s, cut %d: %d blocks formatted, %d kept, %ld cycles\n", kind, int(cut), blank, kept, total);
    std::filesystem::remove(path);
    return cut == Cut::None ? blank != 1600 : blank < 600 || kept < 800;
}

} // namespace

int main()
{
    if (pom2::findResource("roms/apple2cp.rom").empty()) {
        std::printf("SKIP iicplus_format35: need roms/apple2cp.rom\n");
        return 77;
    }
    for (const char* kind : {"po", "woz", "moof"}) if (run(kind, Cut::None)) return 1;
    for (const char* kind : {"po", "woz"})
        for (const Cut cut : {Cut::Eject, Cut::PowerOff}) if (run(kind, cut)) return 1;
    std::printf("OK iicplus_format35\n");
    return 0;
}
