// SPDX-License-Identifier: GPL-3.0-or-later
#include "UniDiskProcessor.h"
#include "ResourcePaths.h"
#include "ByteIO.h"
#include "TestTempPath.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

// A host data packet for unit 1, independent of the drive ROM's receiver.
static uint8_t send(pom2::UniDiskProcessor& drive, uint8_t code,
                    const std::vector<uint8_t>& data)
{
    const size_t odd = data.size() % 7;
    std::vector<uint8_t> frame{0xc3, 0x81, 0x80, 0x82, 0x80, 0x80,
                               uint8_t(0x80 | odd), uint8_t(0x80 | (data.size()/7))};
    uint8_t sum = 0;
    for (size_t i = 1; i < frame.size(); ++i) sum ^= frame[i];
    for (size_t i = 0; i < data.size();) {
        const size_t length = !i && odd ? odd : 7;
        uint8_t high = 0x80;
        for (size_t k = 0; k < length; ++k)
            if (data[i+k] & 0x80) high |= uint8_t(0x40 >> k);
        frame.push_back(high);
        for (size_t k = 0; k < length; ++k) {
            sum ^= data[i];
            frame.push_back(data[i++] | 0x80);
        }
    }
    frame.insert(frame.end(), {uint8_t(sum | 0xaa), uint8_t((sum >> 1) | 0xaa), 0xc8});
    drive.setBusInputs(true, true, true);
    return drive.control(code, data.size(), frame, 1, UINT32_MAX);
}

int main()
{
    if (!std::getenv("POM2_UNIDISK_ROM") && pom2::findResource("roms/unidisk.bin").empty())
        return 77;
    pom2::Disk35Image image;
    pom2::UniDiskProcessor drive(image);
    if (!drive.start()) return 1;
    uint8_t idle[8]{};
    drive.status(idle);
    if (idle[7] != 0xff) {
        std::printf("STATUS $05 after reset ends in %02X, expected FF\n", idle[7]);
        return 1;
    }
    // DA = $0350, INC $0500 / CLC / ADC $0500 / INX / DEY / SEC / RTS.
    // The accumulator depends on the argument and on mutable drive RAM.
    const std::vector<uint8_t> program{0xee,0x00,0x05,0x18,0x6d,0x00,0x05,0xe8,0x88,0x38,0x60};
    if (send(drive, 6, {0, 5}) || send(drive, 7, {0}) ||
        send(drive, 6, {0x50, 3}) || send(drive, 7, program)) return 1;
    auto execute = [](pom2::UniDiskProcessor& proc, uint8_t expected) {
        if (send(proc, 5, {10, 5, 9, 0x20, 0x50, 3})) return false;
        uint8_t status[8]{};
        proc.status(status);
        return status[3] == expected && status[4] == 6 && status[5] == 8 && (status[6] & 1);
    };
    if (!execute(drive, 11)) return 1;
    std::vector<uint8_t> saved;
    drive.appendState(saved);
    // Compare the two clocks after the ROM's final gate write. Only the
    // tail of that routine and rounding to whole IWM groups can be missing.
    pom2::byteio::Reader state(saved.data(), saved.size());
    state.pos = 2048; // drive RAM
    if (!state.has(8 + 7 + 4 + 4 + 8)) return 1;
    const auto cycles = state.u64();
    state.pos += 7 + 4 + 4; // registers, IWM section length, magic
    const auto ticks = state.u64() * 7;
    if (cycles < 500 || ticks > cycles * 4 || cycles * 4 - ticks > 128) {
        std::puts("unexpected UniDisk CPU/IWM ratio");
        return 1;
    }
    if (!execute(drive, 12) || !execute(drive, 13)) return 1;
    pom2::UniDiskProcessor restored(image);
    if (!restored.restoreState(saved.data(), saved.size(), nullptr) || !execute(restored, 12))
        return 1;
    // Another call clears A/X/Y/P, not $5D nor the routine ([C] $E837-$E842).
    restored.clearCallStatus();
    restored.status(idle);
    for (int i = 0; i < 8; ++i)
        if (idle[i] != (i == 7 ? 0xff : 0)) { std::puts("the call status was not cleared"); return 1; }
    // [B] GTE 1987 data book p. 1-11: on the drive's G65SC02 $DB, $CB and $07 are
    // one-byte NOPs. X = 5 at the call, 6 after `op / INX / RTS`.
    for (uint8_t op : {0xdb, 0xcb, 0x07, 0x0f}) {
        uint8_t after[8]{};
        if (send(restored, 6, {0x00, 6}) || send(restored, 7, {op, 0xe8, 0x60}) ||
            send(restored, 5, {0, 5, 0, 0x20, 0, 6})) { std::printf("opcode $%02X stopped the drive\n", op); return 1; }
        restored.status(after);
        if (after[4] != 6) { std::printf("opcode $%02X is no NOP\n", op); return 1; }
    }
    // Reject a packet crossing the end of physical RAM. It must leave the
    // earlier routine intact and callable.
    if (send(restored, 6, {0xff, 7}) || send(restored, 7, {1, 2}) != 0x21 ||
        !execute(restored, 13)) return 1;
    // A bus reset restarts the 65C02 and keeps the RAM ([C] $E761-$E799); FORMAT's
    // interleave and sides go back to $04/$80 ([B] UniDisk TN #4). A routine
    // that never returns holds the processor only until then.
    if (send(restored, 6, {0x62, 0}) || send(restored, 7, {2, 0}) ||
        send(restored, 6, {0x00, 6}) || send(restored, 7, {0x80, 0xfe}) ||
        send(restored, 5, {0, 0, 0, 0x20, 0, 6}) != 0x27) return 1;
    if (!restored.busReset()) return 1;
    std::vector<uint8_t> warm;
    restored.appendState(warm);
    if (warm[0x62] != 4 || warm[0x63] != 0x80 || !execute(restored, 14)) {
        std::printf("bus reset: $62=%02X $63=%02X, or the routine is gone\n", warm[0x62], warm[0x63]);
        return 1;
    }
    // [C] $ED0F: the drive takes the list's first six bytes, whatever its length.
    if (send(restored, 5, {10, 5, 9, 0x20, 0x50, 3, 0})) {
        std::puts("EXECUTE refused a list of seven bytes");
        return 1;
    }
    // $5D is ordinary drive RAM, not a hardwired packet terminator.
    if (send(restored, 6, {0x5d, 0}) || send(restored, 7, {0x42})) return 1;
    restored.status(idle);
    if (idle[7] != 0x42) return 1;
    // A routine that strobes the mechanism's EJECT asks the bay's owner: the
    // private mechanism never takes the medium out, nor writes a file.
    {
        std::vector<uint8_t> blank(819200);
        std::string path = pom2test::tempPath("unidisk-eject.po");
        { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(blank.data()), 819200); }
        pom2::Disk35Image disk;
        if (!disk.loadFile(path)) return 1;
        pom2::UniDiskProcessor ejecting(disk);
        int asked = 0;
        ejecting.setEjectHandler([&] { ++asked; });
        if (!ejecting.start() || send(ejecting, 6, {0x50, 3}) ||
            send(ejecting, 7, {0xad,1,10, 0xad,3,10, 0xad,5,10, 0xad,6,10,
                               0xad,7,10, 0xad,6,10, 0x60})) return 1;
        send(ejecting, 5, {0, 0, 0, 0x20, 0x50, 3});
        if (!asked || !disk.isLoaded()) { std::puts("EJECT bypassed the bay"); return 1; }
        std::remove(path.c_str());
    }
    // The ROM's own FORMAT of a track, called by a downloaded routine: motor
    // and recalibrate, zeros in the sector buffer, track 0 side 0 written in
    // one go of 81427 bits (longer than the turn), then read back by the ROM.
    // Until 2026-12-24 both laps were mixed and its check failed ([C] $E461).
    {
        const std::string path = pom2test::tempPath("unidisk-format.po");
        {
            const std::vector<char> full(819200, 0x55);
            std::ofstream f(path, std::ios::binary);
            f.write(full.data(), std::streamsize(full.size()));
        }
        pom2::Disk35Image disk;
        if (!disk.loadFile(path)) return 1;
        disk.setWriteBackEnabled(true);
        pom2::UniDiskProcessor formatting(disk);
        // JSR $E5F0 / $E3B9 / $E4F7, STZ $16, STZ $14, JSR $E317, BCS +3,
        // JSR $E461, LDA #0, ROL A, RTS: A = 0 when the track verifies.
        if (!formatting.start() || send(formatting, 6, {0, 6}) ||
            send(formatting, 7, {0x20,0xf0,0xe5, 0x20,0xb9,0xe3, 0x20,0xf7,0xe4, 0x64,0x16, 0x64,0x14,
                                 0x20,0x17,0xe3, 0xb0,3, 0x20,0x61,0xe4, 0xa9,0, 0x2a, 0x60}) ||
            send(formatting, 5, {0, 0, 0, 0x20, 0, 6})) return 1;
        uint8_t status[8]{};
        formatting.status(status);
        int zero = 0;
        for (uint32_t b = 0; b < 1600; ++b) {
            uint8_t block[512];
            if (!disk.readBlock(b, block)) return 1;
            bool blank = true, old = true;
            for (const uint8_t v : block) { blank = blank && v == 0; old = old && v == 0x55; }
            if (!blank && !old) { std::printf("block %u is half formatted\n", b); return 1; }
            if (blank) ++zero;
        }
        if (status[3] || zero != 12) {
            std::printf("the ROM's FORMAT of a track: A=%02X, %d of 12 blocks\n", status[3], zero);
            return 1;
        }
        std::remove(path.c_str());
    }
    // The 65C02 against the spindle: sixteen /TACH periods on track 0.
    // [B] 60 pulses a turn (699-0452-A § 3.2.4.11), 394 rpm there, 7.8336 MHz / 4
    // (Apple memo, 2 May 1988): 79 529 cycles, 5302 turns of a 15-cycle loop.
    {
        const std::string path = pom2test::tempPath("unidisk-tach.po");
        {
            const std::vector<char> blank(819200);
            std::ofstream f(path, std::ios::binary);
            f.write(blank.data(), std::streamsize(blank.size()));
        }
        pom2::Disk35Image disk;
        if (!disk.loadFile(path)) return 1;
        pom2::UniDiskProcessor timed(disk);
        // JSR $E614 (motor), $E640 with $0E (/TACH), one whole period to line up,
        // then INC $C0 / BNE / INC $C1 / BIT $0A0E on each level, 16 times.
        if (!timed.start() || send(timed, 6, {0, 5}) ||
            send(timed, 7, {0x20,0x14,0xe6, 0xa9,14, 0x20,0x40,0xe6, 0x64,0xc0, 0x64,0xc1, 0xa2,16,
                            0x2c,0x0e,0x0a, 0x10,0xfb, 0x2c,0x0e,0x0a, 0x30,0xfb,
                            0xe6,0xc0, 0xd0,2, 0xe6,0xc1, 0x2c,0x0e,0x0a, 0x10,0xf5,
                            0xe6,0xc0, 0xd0,2, 0xe6,0xc1, 0x2c,0x0e,0x0a, 0x30,0xf5,
                            0xca, 0xd0,0xe7, 0xa5,0xc0, 0xa6,0xc1, 0x60}) ||
            send(timed, 5, {0, 0, 0, 0x20, 0, 5})) return 1;
        uint8_t status[8]{};
        timed.status(status);
        const int turns = status[3] | status[4] << 8;
        if (turns < 5270 || turns > 5334) {
            std::printf("sixteen /TACH periods took %d loops, expected about 5302\n", turns);
            return 1;
        }
        std::remove(path.c_str());
    }
    // The drive processor started on an empty bay, the disk came later: the
    // ROM strobes MotorOn at start-up with a disk in and before a transfer
    // only, so the first EXECUTE read a stopped platter. The routine enables
    // the drive, reads the data register and looks for D5 AA 96. The same in
    // a session saved before that EXECUTE.
    for (const bool restoredFirst : {false, true}) {
        const std::string path = pom2test::tempPath("unidisk-late.po");
        {
            const std::vector<char> blank(819200);
            std::ofstream f(path, std::ios::binary);
            f.write(blank.data(), std::streamsize(blank.size()));
        }
        const std::vector<uint8_t> search{
            173,13,10, 173,12,10, 173,14,10, 173,9,10, 162,64, 160,0, 136,208,6,
            202,208,3, 169,0, 96, 173,12,10, 16,251, 201,213, 208,238, 173,12,10,
            16,251, 201,170, 208,243, 173,12,10, 16,251, 201,150, 208,234, 169,1, 96};
        pom2::Disk35Image disk;
        pom2::UniDiskProcessor late(disk), again(disk);
        if (!late.start() || send(late, 6, {0x50, 3}) || send(late, 7, search)) return 1;
        if (!disk.loadFile(path)) return 1;
        late.mediaChanged();
        pom2::UniDiskProcessor* proc = &late;
        if (restoredFirst) {
            std::vector<uint8_t> blob;
            late.appendState(blob);
            if (!again.restoreState(blob.data(), blob.size(), nullptr)) return 1;
            proc = &again;
        }
        uint8_t status[8]{};
        if (send(*proc, 5, {0, 0, 0, 0x20, 0x50, 3})) return 1;
        proc->status(status);
        if (status[3] != 1) {
            std::printf("EXECUTE on a disk inserted after start-up found no address mark (%s)\n",
                        restoredFirst ? "restored" : "live");
            return 1;
        }
        std::remove(path.c_str());
    }
    std::puts("UniDisk: arguments, carry, drive RAM and resumed execution verified");
}
