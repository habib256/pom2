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

// Pins the MAME-faithful ATA taskfile core (AtaBlockDevice) — pure logic,
// no ROM required. Covers IDENTIFY capacity, single + multi-sector READ,
// WRITE round-trip, the sector-count==0 ⇒ 256 rule, DRQ/BSY status flow,
// and out-of-range LBA safety. P1 § Cartes de stockage MAME-fidèles.

#include "TestTempPath.h"
#include "AtaBlockDevice.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using pom2::AtaBlockDevice;
using pom2::Block512Backing;

namespace {

constexpr size_t kBlk = Block512Backing::kBlockBytes;

// Deterministic per-block byte pattern.
uint8_t pat(uint32_t blk, size_t i) {
    return static_cast<uint8_t>((blk * 7u + i * 3u + 0x11u) & 0xFF);
}

std::vector<uint8_t> makeImage(uint32_t blocks) {
    std::vector<uint8_t> v(blocks * kBlk);
    for (uint32_t b = 0; b < blocks; ++b)
        for (size_t i = 0; i < kBlk; ++i)
            v[b * kBlk + i] = pat(b, i);
    return v;
}

void setLba(AtaBlockDevice& a, uint32_t lba, uint8_t count) {
    a.cs0_w(2, count);
    a.cs0_w(3, lba & 0xFF);
    a.cs0_w(4, (lba >> 8) & 0xFF);
    a.cs0_w(5, (lba >> 16) & 0xFF);
    a.cs0_w(6, 0xE0 | ((lba >> 24) & 0x0F)); // LBA mode, drive 0
}

// Pull one 512-byte sector out of the data port into dst.
void readSector(AtaBlockDevice& a, uint8_t* dst) {
    for (size_t i = 0; i < 256; ++i) {
        uint16_t w = a.cs0_r(0);
        dst[2 * i]     = static_cast<uint8_t>(w & 0xFF);
        dst[2 * i + 1] = static_cast<uint8_t>(w >> 8);
    }
}

void writeSector(AtaBlockDevice& a, const uint8_t* src) {
    for (size_t i = 0; i < 256; ++i) {
        uint16_t w = static_cast<uint16_t>(src[2 * i]) |
                     (static_cast<uint16_t>(src[2 * i + 1]) << 8);
        a.cs0_w(0, w);
    }
}

// Build a tiny write-protected 2IMG (flags bit0 = 1) on disk; returns its path.
std::string writeWp2img(uint32_t blocks) {
    const auto p = pom2test::tempDir() / "pom2_ata_wp.2mg";
    std::vector<uint8_t> f(64 + blocks * kBlk, 0);
    std::memcpy(f.data(), "2IMG", 4);
    auto wr32 = [&](size_t o, uint32_t v) {
        f[o] = v & 0xFF; f[o + 1] = (v >> 8) & 0xFF;
        f[o + 2] = (v >> 16) & 0xFF; f[o + 3] = (v >> 24) & 0xFF;
    };
    wr32(12, 1);                       // format = ProDOS block order
    wr32(16, 1);                       // flags  = write-protected
    wr32(24, 64);                      // data offset
    wr32(28, blocks * kBlk);           // data length
    std::ofstream o(p, std::ios::binary);
    o.write(reinterpret_cast<const char*>(f.data()),
            static_cast<std::streamsize>(f.size()));
    return p.string();
}

// Every opcode the device does not implement ends with ABRT, ERR, no DRQ
// and the other registers unchanged; every SET FEATURES subcommand outside
// ATA-2 Table 14 ∩ SanDisk Table 5-27 too. [B] ATA-2 X3T10/948D rev 4c
// § 7.20, § 6.2.8, § 7.29. Until 2026-12-22 the unknown ones completed as
// clean no-ops (FLUSH CACHE $E7, WRITE DMA $CA, STANDBY $E0 … "succeeded").
// The CFFA 2.0 firmware's own three ($EC, $20, $30) must still work.
void checkOpcodeTable()
{
    constexpr uint8_t kErrBits = AtaBlockDevice::kStERR | AtaBlockDevice::kStDRQ |
                                 AtaBlockDevice::kStBSY;
    for (unsigned code = 0; code < 256; ++code) {
        const uint8_t cmd = static_cast<uint8_t>(code);
        if (cmd == AtaBlockDevice::kCmdDiagnostic) continue;   // pinned above
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(100), "opcodes", ""));
        a.cs0_w(1, 0x00);                          // no SET FEATURES subcommand
        setLba(a, 5, 1);
        a.cs0_w(7, cmd);
        const uint8_t st = static_cast<uint8_t>(a.cs0_r(7));
        const uint8_t hi = cmd & 0xF0;
        const bool pio = cmd == 0xEC || cmd == 0x20 || cmd == 0x21 ||
                         cmd == 0x30 || cmd == 0x31 || cmd == 0x3C;
        const bool clean = cmd == 0x40 || cmd == 0x41 || hi == 0x70 ||
                           hi == 0x10 || cmd == 0x91 || cmd == 0xC6;
        if (pio) {
            assert((st & kErrBits) == AtaBlockDevice::kStDRQ);
            assert(a.transferInFlight());
            continue;
        }
        if (clean) {
            assert((st & kErrBits) == 0 && a.cs0_r(1) == 0x00);
            if (cmd == 0x40 || cmd == 0x41)        // ends as a READ
                assert(a.cs0_r(2) == 0 && a.cs0_r(3) == 5);
            if (hi == 0x10)                        // LBA mode: all zero
                assert(a.cs0_r(3) == 0 && a.cs0_r(4) == 0 && a.cs0_r(5) == 0 &&
                       a.cs0_r(6) == 0xE0);
            continue;
        }
        // $C4/$C5 without SET MULTIPLE, $EF with feature $00, and the rest.
        assert((st & kErrBits) == AtaBlockDevice::kStERR);
        assert(a.cs0_r(1) == AtaBlockDevice::kErrABRT);
        assert(!a.transferInFlight());
        assert(a.cs0_r(2) == 1 && a.cs0_r(3) == 5 && a.cs0_r(4) == 0 &&
               a.cs0_r(5) == 0 && a.cs0_r(6) == 0xE0);
    }

    for (unsigned code = 0; code < 256; ++code) {
        const uint8_t feature = static_cast<uint8_t>(code);
        const bool known = feature == 0x01 || feature == 0x02 || feature == 0x03 ||
                           feature == 0x55 || feature == 0x66 || feature == 0x81 ||
                           feature == 0xBB || feature == 0xCC;
        AtaBlockDevice a;
        a.cs0_w(1, feature);
        a.cs0_w(2, 0x00);                          // $03: PIO default mode
        a.cs0_w(7, AtaBlockDevice::kCmdFeatures);
        const bool err = (a.cs0_r(7) & AtaBlockDevice::kStERR) != 0;
        assert(err == !known);
        assert(a.cs0_r(1) == (known ? 0x00 : AtaBlockDevice::kErrABRT));
    }
    // Set transfer mode: PIO default ($00/$01) and flow-control mode 0
    // ($08, the mode IDENTIFY word 51 advertises); not mode 1, not DMA.
    const std::pair<uint8_t, bool> modes[] = {{0x00, true}, {0x01, true},
        {0x08, true}, {0x09, false}, {0x0C, false}, {0x10, false},
        {0x22, false}, {0x40, false}};
    for (const auto& mode : modes) {
        AtaBlockDevice a;
        a.cs0_w(1, 0x03);
        a.cs0_w(2, mode.first);
        a.cs0_w(7, AtaBlockDevice::kCmdFeatures);
        assert(((a.cs0_r(7) & AtaBlockDevice::kStERR) == 0) == mode.second);
    }

    // READ VERIFY and SEEK past the end are ID NOT FOUND; RECALIBRATE in CHS
    // mode leaves sector 1 ([B] ATA-2 rev 4c §§ 7.26-7.28).
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(100), "verify", ""));
        setLba(a, 99, 2);
        a.cs0_w(7, AtaBlockDevice::kCmdVerify);
        assert(a.cs0_r(1) == AtaBlockDevice::kErrIDNF);
        assert(a.cs0_r(3) == 100 && a.cs0_r(2) == 1);    // the sector that failed
        assert(!a.transferInFlight());
        setLba(a, 100, 1);
        a.cs0_w(7, 0x7F);
        assert(a.cs0_r(1) == AtaBlockDevice::kErrIDNF);
        setLba(a, 99, 1);
        a.cs0_w(7, 0x70);
        assert((a.cs0_r(7) & AtaBlockDevice::kStERR) == 0);
        a.cs0_w(6, 0xA3); a.cs0_w(3, 9); a.cs0_w(4, 2);  // CHS, head 3
        a.cs0_w(7, 0x1F);
        assert(a.cs0_r(3) == 1 && a.cs0_r(4) == 0 && a.cs0_r(6) == 0xA0);
    }
    // The firmware's own READ ($20) and WRITE ($30) still round-trip, and the
    // "without retries" twins and WRITE VERIFY reach the same sectors.
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(100), "fw", ""));
        uint8_t sector[kBlk];
        for (size_t i = 0; i < kBlk; ++i) sector[i] = static_cast<uint8_t>(i ^ 0x5A);
        setLba(a, 40, 1);
        a.cs0_w(7, 0x3C);
        writeSector(a, sector);
        assert(!a.transferInFlight() && (a.cs0_r(7) & AtaBlockDevice::kStERR) == 0);
        uint8_t back[kBlk];
        setLba(a, 40, 1);
        a.cs0_w(7, 0x21);
        readSector(a, back);
        assert(std::memcmp(sector, back, kBlk) == 0);
    }
    std::printf("ata: unknown opcodes and SET FEATURES values abort OK\n");
}

} // namespace

int main() {
    // SanDisk CF rev 12.0, §§5.1.18–19 and IDENTIFY word 59.
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(1200), "cf-modes", ""));
        auto feature = [&](uint8_t code) { a.cs0_w(1, code); a.cs0_w(7, 0xEF); };
        auto multi = [&](uint8_t count) { a.cs0_w(2, count); a.cs0_w(7, 0xC6); };
        auto srst = [&] { a.cs1_w(6, 4); a.cs1_w(6, 0); };
        auto identify = [&](int heads, int sectors, bool enabled) {
            a.cs0_w(7, 0xEC);
            uint16_t w[256];
            for (auto& v : w) v = a.cs0_r(0);
            assert(w[55] == heads && w[56] == sectors);
            assert(w[59] == (enabled ? 0x101 : 0x100));
            assert(!a.transferInFlight());
        };
        auto aborted = [&] {
            assert(a.cs0_r(1) == AtaBlockDevice::kErrABRT);
            assert((a.cs0_r(7) & (AtaBlockDevice::kStERR | AtaBlockDevice::kStDRQ))
                   == AtaBlockDevice::kStERR);
        };
        identify(16, 63, false);
        for (auto cmd : {0xC4, 0xC5}) {
            setLba(a, 2, 1);
            a.cs0_w(7, cmd);
            aborted();
        }
        multi(1);
        identify(16, 63, true);
        multi(2);
        aborted();
        identify(16, 63, false);
        multi(1);
        multi(0);
        assert(!(a.cs0_r(7) & AtaBlockDevice::kStERR));
        identify(16, 63, false);
        a.cs0_w(6, 7); a.cs0_w(2, 32); a.cs0_w(7, 0x91);
        multi(1);
        feature(0x01);
        feature(0x66);
        srst();
        assert(a.cs0_r(2) == 1 && a.cs0_r(6) == 0);
        setLba(a, 2, 2);
        a.cs0_w(7, 0xC5);
        for (unsigned i = 0; i < 1024; ++i) {
            assert(a.transferInFlight());
            a.cs0_w(0, 0xFF00 | pat(9 + i / 512, i % 512));
            if (i == 300) {
                std::vector<uint8_t> saved;
                a.appendSnapshotState(saved);
                assert(saved.size() == AtaBlockDevice::kSnapshotBytes);
                a.reset();
                assert(a.loadSnapshotState(saved.data(), saved.size()) == saved.size());
            }
        }
        assert(!a.transferInFlight());
        srst();
        setLba(a, 2, 2);
        a.cs0_w(7, 0xC4);
        for (unsigned i = 0; i < 1024; ++i)
            assert(a.cs0_r(0) == pat(9 + i / 512, i % 512));
        assert(!a.transferInFlight() && a.cs0_r(2) == 0 && a.cs0_r(3) == 3);
        feature(0x81);
        identify(8, 32, true);
        feature(0x01);
        feature(0xCC);
        srst();
        identify(16, 63, false);
        multi(1);
        feature(0x66);
        feature(0x01);
        a.reset();
        identify(16, 63, false);
    }
    {
        AtaBlockDevice a;
        setLba(a, 0x1234567, 3);
        a.cs0_w(7, AtaBlockDevice::kCmdNop);
        assert(a.cs0_r(1) == AtaBlockDevice::kErrABRT);
        assert((a.cs0_r(7) & (AtaBlockDevice::kStERR | AtaBlockDevice::kStDRQ |
                              AtaBlockDevice::kStBSY)) == AtaBlockDevice::kStERR);
        assert(a.cs0_r(2) == 3 && a.cs0_r(3) == 0x67 && a.cs0_r(4) == 0x45 &&
               a.cs0_r(5) == 0x23 && a.cs0_r(6) == 0xE1);
    }

    // EXECUTE DEVICE DIAGNOSTIC: code 01h ("Device 0 passed") and the
    // post-reset taskfile, whichever device bit is set. [B] ATA-2 rev 4c
    // § 7.13, Table 11: 00h would mean "Device 0 failed".
    {
        AtaBlockDevice a;
        setLba(a, 0x1234567, 3);
        a.cs0_w(6, 0xF0);                       // the absent slave selected
        a.cs0_w(7, AtaBlockDevice::kCmdDiagnostic);
        assert(a.cs0_r(1) == 0x01);
        assert((a.cs0_r(7) & (AtaBlockDevice::kStERR | AtaBlockDevice::kStDRQ |
                              AtaBlockDevice::kStBSY)) == 0);
        assert(a.cs0_r(2) == 1 && a.cs0_r(3) == 1 && a.cs0_r(4) == 0 &&
               a.cs0_r(5) == 0 && a.cs0_r(6) == 0);
    }

    // The in-memory loader has the same 16-bit block-address ceiling as
    // the file loader. A refused replacement must retain the current image.
    {
        Block512Backing backing;
        const size_t maximum = Block512Backing::kMaxBlocks * kBlk;
        assert(backing.loadFromBytes(std::vector<uint8_t>(maximum, 0), "max-blocks", ""));
        assert(backing.blockCount() == Block512Backing::kMaxBlocks);
        backing.writeByte(maximum - 1, 0xA5);
        assert(!backing.loadFromBytes(std::vector<uint8_t>(maximum + kBlk, 0),
                                      "oversized-blocks", ""));
        assert(backing.path() == "max-blocks");
        assert(backing.blockCount() == Block512Backing::kMaxBlocks);
        assert(backing.readByte(maximum - 1) == 0xA5);
        assert(backing.hasUnsavedChanges());
        assert(!backing.lastError().empty());
    }

    // Block numbers are untrusted 32-bit values. On a 32-bit host a byte
    // offset computed before the range check can wrap back into block zero.
    {
        Block512Backing backing;
        assert(backing.loadFromBytes(makeImage(4), "block-bounds", ""));
        uint8_t buf[kBlk];
        for (const uint32_t block : {0x00800000u, 0x00800001u, 0xFFFFFFFFu}) {
            std::memset(buf, 0xCD, sizeof buf);
            assert(!backing.readBlock(block, buf));
            for (const uint8_t byte : buf) assert(byte == 0xCD);
            assert(!backing.writeBlock(block, buf));
        }
        assert(!backing.hasUnsavedChanges());
        assert(backing.readBlock(0, buf));
        for (size_t i = 0; i < kBlk; ++i) assert(buf[i] == pat(0, i));
    }

    // ── IDENTIFY reports the LBA28 capacity ───────────────────────────────
    {
        AtaBlockDevice a;
        // A full 32 MiB image announces one block less there: the firmware's
        // STATUS keeps 16 bits of the last partition's size, and said 0.
        {
            AtaBlockDevice full;
            assert(full.backing().loadFromBytes(std::vector<uint8_t>(65536u * 512u), "full", ""));
            full.cs0_w(7, AtaBlockDevice::kCmdIdentify);
            uint16_t w[256];
            for (auto& x : w) x = full.cs0_r(0);
            assert(w[57] == 0xFFFF && w[58] == 0 && w[60] == 0 && w[61] == 1);
        }
        const uint32_t blocks = 100;
        assert(a.backing().loadFromBytes(makeImage(blocks), "ata-test", ""));
        a.cs0_w(7, AtaBlockDevice::kCmdIdentify);
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) != 0); // data ready
        uint16_t id[256];
        for (size_t i = 0; i < 256; ++i) id[i] = a.cs0_r(0);
        const uint32_t total =
            static_cast<uint32_t>(id[60]) | (static_cast<uint32_t>(id[61]) << 16);
        assert(total == blocks);
        // Model starts with "POM2" and ends with a space-padded word.
        assert(id[27] == 0x504F && id[28] == 0x4D32 && id[46] == 0x2020);
        // Words 57-58 (current capacity) must ALSO carry the count — the CFFA
        // firmware sizes its partitions from these, not 60-61. Zero here =>
        // "Could not boot partition 1 / Err $28".
        const uint32_t cur =
            static_cast<uint32_t>(id[57]) | (static_cast<uint32_t>(id[58]) << 16);
        assert(cur == blocks);
        assert(id[53] & 0x0001);                       // words 54-58 valid
        // ...and word 53 bit 0 is a CLAIM about words 54-56 (current logical
        // geometry, ATA-1 §6.2.1.6). They were left at ZERO while the flag
        // said they were valid, so a host that trusts the flag computed a
        // zero-cylinder, zero-head drive (bug hunt 4 #25).
        assert(id[55] != 0 && id[56] != 0);           // heads, sectors/track
        assert(id[54] == blocks / (static_cast<uint32_t>(id[55]) * id[56]));
        assert(id[55] == id[3] && id[56] == id[6]);   // agrees with words 1/3/6
        assert(id[49] & 0x0200);                       // LBA supported
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) == 0); // transfer drained
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRDY);
    }

    // ── Single-sector READ matches the backing pattern ────────────────────
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(16), "r", ""));
        setLba(a, 3, 1);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ);
        uint8_t buf[kBlk];
        readSector(a, buf);
        for (size_t i = 0; i < kBlk; ++i) assert(buf[i] == pat(3, i));
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) == 0);
    }

    // ── Multi-sector READ spans consecutive LBAs ──────────────────────────
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(16), "rm", ""));
        setLba(a, 6, 3);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        for (uint32_t s = 0; s < 3; ++s) {
            assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ);
            uint8_t buf[kBlk];
            readSector(a, buf);
            for (size_t i = 0; i < kBlk; ++i) assert(buf[i] == pat(6 + s, i));
        }
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) == 0); // done after 3
    }

    // ── WRITE round-trips through the backing ─────────────────────────────
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(16), "w", ""));
        uint8_t src[kBlk];
        for (size_t i = 0; i < kBlk; ++i) src[i] = static_cast<uint8_t>(0xC0 ^ i);
        setLba(a, 5, 1);
        a.cs0_w(7, AtaBlockDevice::kCmdWrite);
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ); // host may feed data
        writeSector(a, src);
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) == 0);
        uint8_t back[kBlk];
        assert(a.backing().readBlock(5, back));
        for (size_t i = 0; i < kBlk; ++i) assert(back[i] == src[i]);
        // Re-read block 5 through the ATA path too.
        setLba(a, 5, 1);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        uint8_t rd[kBlk];
        readSector(a, rd);
        for (size_t i = 0; i < kBlk; ++i) assert(rd[i] == src[i]);
        assert(a.backing().hasUnsavedChanges()); // block 5 marked dirty
    }

    // ── sectorCount == 0 means 256 sectors (DRQ persists past sector 1) ────
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(257), "c0", ""));
        setLba(a, 0, 0); // count 0 ⇒ 256
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        uint8_t buf[kBlk];
        for (int remaining = 256; remaining > 0; --remaining) {
            assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ);
            readSector(a, buf);
            assert(a.cs0_r(2) == remaining - 1);
        }
        assert(!(a.cs0_r(7) & (AtaBlockDevice::kStDRQ | AtaBlockDevice::kStERR)));
    }

    // ── Out-of-range READ is ID NOT FOUND, not a clean zero-filled sector ──
    // [B] ATA-2 rev 4c § 6.2.8 (text layer): IDNF ($10) = "the requested sector's
    // ID field could not be found". POM2 handed the caller 512 zeros with DRDY|DSC and no ERR —
    // so a driver walking past the end of a truncated image read an empty
    // block as real data. WRITE already refused; READ is the half that was
    // missing (bug hunt 4 #11).
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(4), "oor", ""));
        setLba(a, 1000, 1);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        const uint8_t st = static_cast<uint8_t>(a.cs0_r(7));
        assert((st & AtaBlockDevice::kStERR) != 0);   // error flagged
        assert((st & AtaBlockDevice::kStDRQ) == 0);   // no data phase
        assert((static_cast<uint8_t>(a.cs0_r(1)) &
                AtaBlockDevice::kErrIDNF) != 0);

        // A multi-sector READ that crosses the end gives the sectors the medium
        // has, then the error, and the registers name the first one it has not.
        // [B] SanDisk CF OEM manual rev 12.0 §§ 5.1.11, 5.1.13; ATA-2 rev 4c § 7.25.
        a.cs0_w(2, 1); a.cs0_w(7, 0xC6);
        for (const uint8_t op : {AtaBlockDevice::kCmdRead, AtaBlockDevice::kCmdReadMulti}) {
            setLba(a, 2, 5);
            a.cs0_w(7, op);
            uint8_t got[kBlk], want[kBlk];
            for (uint32_t b = 2; b < 4; ++b) {
                assert(a.cs0_r(7) == (AtaBlockDevice::kStDRDY | AtaBlockDevice::kStDSC | AtaBlockDevice::kStDRQ));
                readSector(a, got);
                assert(a.backing().readBlock(b, want) && !std::memcmp(got, want, kBlk));
            }
            assert(a.cs0_r(1) == AtaBlockDevice::kErrIDNF);
            assert((a.cs0_r(7) & AtaBlockDevice::kStERR) != 0);
            assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) == 0);
            assert(a.cs0_r(3) == 4 && a.cs0_r(2) == 3 && !a.transferInFlight());
        }

        // The LAST in-range sector still reads: the bound is `>=`, and
        // getting it backwards would break the last block of every volume.
        setLba(a, 3, 1);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        assert((a.cs0_r(7) & AtaBlockDevice::kStERR) == 0);
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) != 0);
        uint8_t buf[kBlk];
        readSector(a, buf);
        for (size_t i = 0; i < kBlk; ++i) assert(buf[i] == pat(3, i));
    }

    // ── Device-select bit: the SLAVE address answers nothing ──────────────
    // Register 6 bit 4 (IDE_DEVICE_HEAD_DRV) picks master/slave on the shared
    // cable. POM2 read it NOWHERE, so the CFFA firmware's slave scan — which
    // MAME deliberately enables by patching m_rom[0x800]/[0x801] to 0x0D
    // (a2cffa.cpp device_start, copied in CffaCard::loadRom), and which the
    // firmware drives at $CCC with `LDA $05F8,Y / EOR #$10 / STA $C08E,X` —
    // found a SECOND drive that was the same medium, and a write addressed to
    // it landed on the master's image (bug hunt 4 #6).
    // [B] ATA-2 rev 4c § 8.7 d-e (text layer), Device 0 alone: Status and
    // Alternate Status read 00h, every other register as Device 0's.
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(16), "sel", ""));

        // Master: IDENTIFY works and reports the medium.
        a.cs0_w(6, 0xA0);                       // bit 4 clear = master
        a.cs0_w(7, AtaBlockDevice::kCmdIdentify);
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) != 0);
        for (size_t i = 0; i < 256; ++i) (void)a.cs0_r(0);

        // Slave: status reads 0 (DRDY clear = "nobody home"), the other
        // registers read back, and the command is not executed at all.
        a.cs0_w(2, 0x12);
        a.cs0_w(3, 0x34);
        a.cs0_w(6, 0xB0);                       // bit 4 set = slave
        a.cs0_w(7, AtaBlockDevice::kCmdIdentify);
        assert(a.cs0_r(7) == 0x0000);
        assert(a.cs1_r(6) == 0x0000);           // alternate status too
        assert(a.cs0_r(6) == 0xB0);             // as Device 0's
        assert(a.cs0_r(2) == 0x12 && a.cs0_r(3) == 0x34);
        assert(a.cs0_r(0) == 0x0000);           // the data port stays shut

        // And a WRITE addressed to the slave must not reach the master's
        // medium. Feed a whole sector at the slave address, then check the
        // block through the backing.
        uint8_t before[kBlk];
        assert(a.backing().readBlock(3, before));
        a.cs0_w(2, 1);
        a.cs0_w(3, 3);
        a.cs0_w(4, 0);
        a.cs0_w(5, 0);
        a.cs0_w(6, 0xF0);                       // LBA mode, drive 1 (slave)
        a.cs0_w(7, AtaBlockDevice::kCmdWrite);
        for (size_t i = 0; i < 256; ++i) a.cs0_w(0, 0xDEAD);
        uint8_t after[kBlk];
        assert(a.backing().readBlock(3, after));
        for (size_t i = 0; i < kBlk; ++i) assert(after[i] == before[i]);
        assert(!a.backing().hasUnsavedChanges());

        // Back to the master and the device is there again.
        a.cs0_w(6, 0xA0);
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRDY) != 0);
    }

    // Switching to the absent slave during a master PIO write must leave
    // both the master's medium and its partially filled sector untouched.
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(4), "pio-select", ""));
        uint8_t before[kBlk];
        assert(a.backing().readBlock(2, before));
        setLba(a, 2, 1);
        a.cs0_w(7, AtaBlockDevice::kCmdWrite);
        a.cs0_w(0, 0x1234);                    // first word for the master

        a.cs0_w(6, 0xF0);                      // select the absent slave
        for (size_t i = 0; i < 256; ++i) a.cs0_w(0, 0xDEAD);
        uint8_t after[kBlk];
        assert(a.backing().readBlock(2, after));
        assert(std::memcmp(before, after, kBlk) == 0);
        assert(!a.backing().hasUnsavedChanges());

        a.cs0_w(6, 0xE0);                      // resume the master transfer
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) != 0);
        for (size_t i = 1; i < 256; ++i) a.cs0_w(0, 0x5678);
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) == 0);
        assert(a.backing().readBlock(2, after));
        assert(after[0] == 0x34 && after[1] == 0x12);
        for (size_t i = 2; i < kBlk; i += 2)
            assert(after[i] == 0x78 && after[i + 1] == 0x56);
    }

    // ── WRITE to a write-protected device aborts (ERR), no silent success ──
    {
        AtaBlockDevice a;
        const std::string p = writeWp2img(8);
        assert(a.backing().loadImage(p));
        assert(a.backing().isWriteProtected());
        setLba(a, 2, 1);
        a.cs0_w(7, AtaBlockDevice::kCmdWrite);
        const uint8_t st = static_cast<uint8_t>(a.cs0_r(7));
        assert((st & AtaBlockDevice::kStERR) != 0);   // error flagged in Status
        assert((st & AtaBlockDevice::kStDRQ) == 0);   // data phase NOT granted
        assert((static_cast<uint8_t>(a.cs0_r(1)) & AtaBlockDevice::kErrABRT) != 0);
        assert(!a.backing().hasUnsavedChanges());      // nothing written
        std::filesystem::remove(p);
    }

    // ── Out-of-range WRITE aborts before accepting 512 bytes ──────────────
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(4), "oor-write", ""));
        setLba(a, 4, 1);                 // first block past the image
        a.cs0_w(7, AtaBlockDevice::kCmdWrite);
        const uint8_t st = static_cast<uint8_t>(a.cs0_r(7));
        assert((st & AtaBlockDevice::kStERR) != 0);
        assert((st & AtaBlockDevice::kStDRQ) == 0);
        // Not DF: ATA-1's Drive Write Fault is a write attempted and failed,
        // not a command refused before data moved (MAME sets ERR only).
        assert((st & AtaBlockDevice::kStDF) == 0);
        // IDNF, not ABRT: an address off the end and a write-protected medium
        // are different faults and used to share one Error code, so a driver
        // could not tell "locked disk" from "block past the end" (ATA-1 §9.1).
        assert((static_cast<uint8_t>(a.cs0_r(1)) &
                AtaBlockDevice::kErrIDNF) != 0);
        assert(!a.backing().hasUnsavedChanges());

        // A multi-sector WRITE that crosses the end writes the sectors the
        // medium has, whole, and ends in error at the first it has not (the
        // SanDisk manual's Write Sector(s), as for the READ above).
        a.cs0_w(2, 1); a.cs0_w(7, 0xC6);
        setLba(a, 2, 3);
        a.cs0_w(7, AtaBlockDevice::kCmdWriteMulti);
        uint8_t src[kBlk], got[kBlk];
        std::memset(src, 0xA7, kBlk);
        writeSector(a, src);
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ);
        writeSector(a, src);
        assert(a.cs0_r(1) == AtaBlockDevice::kErrIDNF);
        assert((a.cs0_r(7) & AtaBlockDevice::kStERR) != 0);
        assert((a.cs0_r(7) & AtaBlockDevice::kStDRQ) == 0);
        assert(a.cs0_r(3) == 4 && a.cs0_r(2) == 1);
        for (uint32_t b = 0; b < 4; ++b)
            assert(a.backing().readBlock(b, got) && (b >= 2) == !std::memcmp(got, src, kBlk));
    }

    // ATA-2 §§7.2, 7.18. A zero track length cannot describe sectors
    // numbered from 1 through at most 255. No transfer until recovery.
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(64), "bad-chs", ""));
        a.cs0_w(6, 0xA7);
        a.cs0_w(2, 0);
        a.cs0_w(7, 0x91);
        assert(a.cs0_r(7) & AtaBlockDevice::kStERR);
        assert(a.cs0_r(1) == AtaBlockDevice::kErrABRT);
        a.cs0_w(7, 0xEC);
        for (int i = 0; i < 256; ++i) {
            const auto word = a.cs0_r(0);
            if (i == 53) assert(!(word & 1));
            if (i == 55) assert(word == 16);
        }
        std::vector<uint8_t> saved;
        a.appendSnapshotState(saved);
        for (int recovery = 0; recovery < 3; ++recovery) {
            assert(a.loadSnapshotState(saved.data(), saved.size()) == saved.size());
            for (int op : {0x20, 0x30, 0x40, 0x70, 0x21, 0x31, 0x41, 0x3C}) {
                setLba(a, 2, 1);
                a.cs0_w(7, op);
                assert(a.cs0_r(1) == AtaBlockDevice::kErrIDNF);
                assert((a.cs0_r(7) & (AtaBlockDevice::kStERR | AtaBlockDevice::kStDRQ)) == AtaBlockDevice::kStERR);
                assert(!a.transferInFlight());
            }
            a.cs0_w(6, 0xA0);
            a.cs0_w(3, 1);
            a.cs0_w(7, 0x20);
            assert(a.cs0_r(1) == AtaBlockDevice::kErrIDNF);
            if (recovery == 0) {
                a.cs0_w(2, 32);
                a.cs0_w(7, 0x91);
            } else if (recovery == 1) {
                a.cs1_w(6, 4);
                a.cs1_w(6, 0);
            } else a.reset();
            setLba(a, 2, 1);
            a.cs0_w(7, 0x40);
            assert(!(a.cs0_r(7) & AtaBlockDevice::kStERR));
        }
    }

    // ── CHS addressing (devHead bit 6 clear) ──────────────────────────────
    // [B] ATA-2 §§6.2.7, 7.2. With bit 6 clear, the taskfile decodes as
    // cylinder/head/sector through the latched geometry — POM2 used to
    // decode the same registers as a raw LBA28 and read the wrong block.
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(1200), "chs", ""));

        // Default geometry = IDENTIFY page: 16 heads × 63 sectors.
        // C/H/S 1/2/5 → LBA (1×16 + 2)×63 + 5 − 1 = 1138.
        a.cs0_w(2, 1);            // sector count
        a.cs0_w(3, 5);            // sector number (1-based)
        a.cs0_w(4, 1);            // cylinder low
        a.cs0_w(5, 0);            // cylinder high
        a.cs0_w(6, 0xA0 | 2);     // head 2, bit 6 CLEAR = CHS
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ);
        uint8_t buf[kBlk];
        readSector(a, buf);
        for (size_t i = 0; i < kBlk; ++i) assert(buf[i] == pat(1138, i));

        // INITIALIZE DEVICE PARAMETERS ($91) re-latches the geometry
        // [B] ATA-2 §7.18. Select 32 sectors per track and 8 heads.
        // C/H/S 2/3/9 → LBA (2×8 + 3)×32 + 9 − 1 = 616.
        a.cs0_w(2, 32);           // sectors per track
        a.cs0_w(6, 0xA0 | 7);     // heads = (devHead & 0x0F) + 1 = 8
        a.cs0_w(7, AtaBlockDevice::kCmdInitParams);
        assert((a.cs0_r(7) & AtaBlockDevice::kStERR) == 0);

        a.cs0_w(2, 1);
        a.cs0_w(3, 9);
        a.cs0_w(4, 2);
        a.cs0_w(5, 0);
        a.cs0_w(6, 0xA0 | 3);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ);
        readSector(a, buf);
        for (size_t i = 0; i < kBlk; ++i) assert(buf[i] == pat(616, i));

        a.cs0_w(2, 1); a.cs0_w(7, 0xC6);
        for (const auto cmd : {AtaBlockDevice::kCmdRead, AtaBlockDevice::kCmdWrite,
                               AtaBlockDevice::kCmdReadMulti, AtaBlockDevice::kCmdWriteMulti}) {
            for (const int sector : {0, 33, 1}) {
                a.cs0_w(2, 1);
                a.cs0_w(3, sector);
                a.cs0_w(6, sector == 1 ? 0xA8 : 0xA0);  // head 8 exceeds 8-head geometry
                a.cs0_w(7, cmd);
                assert((a.cs0_r(7) & (AtaBlockDevice::kStERR | AtaBlockDevice::kStDRQ))
                       == AtaBlockDevice::kStERR);
                assert(a.cs0_r(1) & AtaBlockDevice::kErrIDNF);
            }
        }
    }

    // The largest accepted CHS geometry must roll sector 255 to sector 1
    // of the next head/cylinder, rather than wrapping the register to zero.
    for (const uint8_t command : {AtaBlockDevice::kCmdRead, AtaBlockDevice::kCmdWrite}) {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(1020), "chs-255", ""));
        a.cs0_w(2, 255);
        a.cs0_w(6, 0xA1);                 // two heads, 255 sectors each
        a.cs0_w(7, AtaBlockDevice::kCmdInitParams);
        a.cs0_w(2, 2);                    // two sectors: the roll is between them
        a.cs0_w(3, 255);
        a.cs0_w(4, 0);
        a.cs0_w(5, 0);
        a.cs0_w(6, 0xA1);                 // cylinder 0, final head/sector
        a.cs0_w(7, command);
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ);
        uint8_t buf[kBlk]{};
        for (uint32_t i = 0; i < 2; ++i) {
            for (size_t j = 0; j < kBlk; ++j) buf[j] = pat(509 + i, j);
            if (command == AtaBlockDevice::kCmdRead) readSector(a, buf);
            else writeSector(a, buf);
        }
        assert(a.cs0_r(3) == 1);           // first sector of cylinder 1
        assert((a.cs0_r(6) & 0x0F) == 0);
        assert(a.cs0_r(4) == 1 && a.cs0_r(5) == 0);
        assert(a.cs0_r(2) == 0);

        // A command reusing the updated address must read block 510, not
        // the previous track's first sector through the sector-zero fallback.
        a.cs0_w(2, 1);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        readSector(a, buf);
        for (size_t i = 0; i < kBlk; ++i) assert(buf[i] == pat(510, i));
    }

    // Bound hostile/sparse HDV files before allocating their apparent size.
    {
        const auto p = pom2test::tempDir() /
                       "pom2_oversized_sparse.hdv";
        { std::ofstream f(p, std::ios::binary); f.put('\0'); }
        std::filesystem::resize_file(p, 65u * 1024u * 1024u);
        AtaBlockDevice a;
        assert(!a.backing().loadImage(p.string()));
        std::filesystem::remove(p);
    }

    std::printf("ata_block_device_test: OK\n");
    // ── The taskfile steps across a multi-sector transfer (MAME next_sector) ──
    // A driver that reads the registers back after a READ must see where the
    // head stopped: the last sector read, count 0. They used to stand still,
    // then to end one past it (until 2026-12-23).
    {
        AtaBlockDevice a;
        const uint32_t blocks = 100;
        assert(a.backing().loadFromBytes(makeImage(blocks), "ata-adv", ""));
        // LBA28: 3 sectors from 5 → registers say 7, count 0.
        a.cs0_w(2, 3);
        a.cs0_w(3, 5); a.cs0_w(4, 0); a.cs0_w(5, 0);
        a.cs0_w(6, 0xE0);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        uint8_t buf[512];
        for (int i = 0; i < 3; ++i) readSector(a, buf);
        assert((a.cs0_r(3) & 0xFF) == 7 && (a.cs0_r(4) & 0xFF) == 0);
        assert((a.cs0_r(2) & 0xFF) == 0 && "sector count must count down to 0");
        assert((a.cs0_r(6) & 0x0F) == 0);
        // CHS through the default 16 × 63 geometry: sector 63 of head 0 is
        // the last of its track, so the second sector is head 1, sector 1,
        // and the registers end there.
        a.cs0_w(2, 2);
        a.cs0_w(3, 63); a.cs0_w(4, 0); a.cs0_w(5, 0);
        a.cs0_w(6, 0xA0);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        for (int i = 0; i < 2; ++i) readSector(a, buf);
        assert((a.cs0_r(3) & 0xFF) == 1 && (a.cs0_r(6) & 0x0F) == 1);
        assert((a.cs0_r(2) & 0xFF) == 0);
        // The last block of the medium: the registers never leave it.
        a.cs0_w(2, 1);
        a.cs0_w(3, 99); a.cs0_w(4, 0); a.cs0_w(5, 0);
        a.cs0_w(6, 0xE0);
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        readSector(a, buf);
        assert((a.cs0_r(3) & 0xFF) == 99 && (a.cs0_r(2) & 0xFF) == 0);
        // READ VERIFY, 2 sectors from 5.
        a.cs0_w(2, 2);
        a.cs0_w(3, 5);
        a.cs0_w(7, AtaBlockDevice::kCmdVerify);
        assert((a.cs0_r(3) & 0xFF) == 6 && (a.cs0_r(2) & 0xFF) == 0);
        // IDENTIFY is not a sector operation: it leaves the address alone.
        a.cs0_w(3, 0x11); a.cs0_w(2, 0x22);
        a.cs0_w(7, AtaBlockDevice::kCmdIdentify);
        readSector(a, buf);
        assert((a.cs0_r(3) & 0xFF) == 0x11 && (a.cs0_r(2) & 0xFF) == 0x22);
        std::printf("ata: taskfile advances across a multi-sector transfer OK\n");
    }

    // ── A reset leaves the taskfile as ATA-2 says, geometry back to default ──
    // [B] ATA-2 rev 4c § 8.1.1 g / § 8.2.1 g: SC 01h, SN 01h, cylinder 0,
    // D/H 00h; § 8.1.1 h + Annex A.4: Error 01h (device 0 passed, no device
    // 1). POM2 left SC 0, SN 0, D/H $A0 until 2026-11-29. [B] § 7.2 and the
    // SanDisk CF manual § 5.1.18: the default translation geometry comes
    // back on a reset, SRST included. No feature $66 was sent here.
    {
        AtaBlockDevice a;
        assert(a.backing().loadFromBytes(makeImage(1200), "ata-reset", ""));
        // Latch an odd geometry ($91: 32 spt, 8 heads) and dirty every
        // taskfile register.
        a.cs0_w(2, 32);
        a.cs0_w(6, 0xA0 | 7);
        a.cs0_w(7, AtaBlockDevice::kCmdInitParams);
        a.cs0_w(2, 0x5A); a.cs0_w(3, 0x77); a.cs0_w(4, 0x12); a.cs0_w(5, 0x34);
        a.cs0_w(6, 0xE5);

        a.cs1_w(6, 0x04);                       // SRST high...
        // [B] ATA-2 § 8.2.1 b, f, h: BSY while it is held; § 6.2.12: a
        // command block write is then ignored.
        assert(a.cs0_r(7) == AtaBlockDevice::kStBSY);
        assert(a.cs1_r(6) == AtaBlockDevice::kStBSY);
        a.cs0_w(2, 0x5A);
        a.cs0_w(7, AtaBlockDevice::kCmdIdentify);
        assert(!a.transferInFlight());
        a.cs1_w(6, 0x00);                       // ...and released
        assert(a.cs0_r(1) == 0x01 && "error = 01h, diagnostics passed");
        assert(a.cs0_r(2) == 0x01 && "sector count = 01h");
        assert(a.cs0_r(3) == 0x01 && "sector number = 01h");
        assert(a.cs0_r(4) == 0x00 && a.cs0_r(5) == 0x00 && "cylinder = 0");
        assert(a.cs0_r(6) == 0x00 && "device/head = 00h");
        assert((a.cs0_r(7) & (AtaBlockDevice::kStBSY | AtaBlockDevice::kStDRQ |
                              AtaBlockDevice::kStERR)) == 0);
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRDY);

        // CHS straight off the reset values: C/H/S 0/0/1 + head 1 through
        // the DEFAULT 16 × 63 geometry is LBA 63; under the 8 × 32 one $91
        // latched it would have been 32.
        a.cs0_w(6, 0x01);                       // CHS, master, head 1
        a.cs0_w(7, AtaBlockDevice::kCmdRead);
        assert(a.cs0_r(7) & AtaBlockDevice::kStDRQ);
        uint8_t buf[kBlk];
        readSector(a, buf);
        for (size_t i = 0; i < kBlk; ++i) assert(buf[i] == pat(63, i));
        std::printf("ata: reset leaves the ATA-2 signature and default geometry OK\n");
    }

    checkOpcodeTable();
    return 0;
}
