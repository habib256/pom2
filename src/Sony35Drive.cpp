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

// Port of MAME's Apple 3.5" Sony drive model (`applefdintf_device::add_35`
// + `floppy_image_device` SENSE / phase decoder). The "phases-as-command"
// protocol is in Apple's 800K ERS 699-0452-A ([B], below). It is not in the
// Apple IIGS Hardware Reference (Second Edition, OCR): ch. 6 is the Apple
// Desktop Bus, and ch. 7 names the lines stepper motor phases. MAME's is
// `mac_floppy_device::seek_phase_w` and `::wpt_r` in
// `src/devices/imagedev/floppy.cpp:3242-3395 @ mame0289`. Per-track state
// (write-protect tab, disk-in switch) comes from the attached `Disk35Image`.
//
// Register table, both directions indexed by { SEL/HDSEL, CA2, CA1, CA0 }
// (bit 3 is the drive's SEL line, which is also its HEAD select — NOT the
// IWM's drive select; [D] MAME `m_reg = (phases & 7) | (m_actual_ss ? 8 : 0)`,
// floppy.cpp:3328 @ mame0289). Read side: [B] Apple 699-0452-A 800K ERS
// Table 1, sheet 17 (page image); [E] tashnotes mci.md (lampmerchant/
// tashnotes, mirrored at bitsavers pdf/apple/disk/sony/tashnotes_floppy/),
// "800 KB GCR Drive"; [D] MAME wpt_r, floppy.cpp:3242-3315 @ mame0289.
// Write side: ERS § 3.1.2 (four latches, CA2 = the value: /DIRTN, /STEP,
// /MOTORON, EJECT); tashnotes adds the SEL=1 commands.
//
//   addr  read SENSE                      write strobe
//   ----  ------------------------------------------------------------
//   0x0   /DIRTN (1 after DirPrev)        DirNext  (dir → cyl+1)
//   0x1   /STEP (always 1: no delay)      StepOn   (one step)
//   0x2   /MOTORON (0 = running)          MotorOn
//   0x3   EJECT latch, see below          EjectOff (no-op)
//   0x4   [B] RDDATA head 0 ([A] 0 at rest) DirPrev  (dir → track 0)
//   0x5   unassigned in [B]; [A] reads 0 (SUPERDRIVE)
//   0x6   /SINGLE SIDE (1 = two heads)    MotorOff
//   0x7   /DRVIN (0 = drive present)      EjectOn
//   0x8   /CSTIN (1 = NO disk)            —
//   0x9   /WRTPRT (0 = protected/empty)   MFMModeOn  (GCR drive: no-op)
//   0xA   /TKO (0 = track 0)              —
//   0xB   /TACH (60 pulses a turn)        —
//   0xC   [B] RDDATA head 1 ([A] 0 at rest) [E] tashnotes "Reset SWITCHED": no-op (a)
//   0xD   unassigned in [B]; [A] reads 0 GCRModeOn
//   0xE   /READY (0 = medium + motor on)  —
//   0xF   REVISED (1 = 699-0326, 800K)    —
//   (a) [E] Apple's driver names agree (bitsavers
//   Apple_drive_command_and_status_codes.pdf: wNoDiskInPlAdr "will reset the eject
//   latch"); [C] the 341-0438-A strobes it at drive init ($D374). [F] An 800K drive's answer.
//
// [A] in the table: robertrico/a2m2053_controller @ 9eb1d0f7, docs/captures/
// m1/, one 800K unit, motor off; the same captures read 0x1 = 1, 0x6 = 1 and
// 0x7 = 0.
//
// Register 3: the EJECT latch. [B] ERS 699-0452-A sheet 17 Table 1 and sheet
// 19 § 3.2.4.4 (page images): "EJECT is set to low at rising edge of /CSTIN
// or 2 sec maximum after rising edge of EJECT. When power is turned on, EJECT
// is set to low." [A] the captures above: 0 with no disk and with one;
// docs/build_log/m2.md step 4: high at the strobe, low about 2 s later when
// the eject stalls. [E] tashnotes ("SWITCHED") and [D] MAME (`!m_dskchg`,
// floppy.cpp:3269 @ mame0289) read a disk-switched flag there instead.
// [F] Other mechanisms than that unit. Settled by: the same read on them.
// Registers 4 and C carry the read data on the real drive; POM2 serves flux
// to the IWM whatever the address (the //c Plus ROM selects 4/C before it
// reads: bank 1 $E4E5-$E4E8).

#include "Sony35Drive.h"

#include "ByteIO.h"

#include "Sony35Gcr.h"
#include "CpuClock.h"
#include "Disk35Image.h"
#include "FloppySoundSink.h"
#include "Logger.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace pom2 {

namespace {

constexpr uint8_t kBitCA0   = 0x01;
constexpr uint8_t kBitCA1   = 0x02;
constexpr uint8_t kBitCA2   = 0x04;
constexpr uint8_t kBitLSTRB = 0x08;

// ── Sony zoned-recording geometry (MAME flopimg.cpp:2021-2028 @ mame0289) ──────────
// [B] Apple 699-0452-A 800K Double-Sided Drive ERS (Sep 1986, bitsavers
//     pdf/apple/disk/sony/MP-F51_specs/, OCR text layer) § 2.16 — "Track
//     00 to track 15 : 394 RPM / 16-31 : 429 / 32-47 : 472 / 48-63 : 525 /
//     64-79 : 590", ±2.5 %: the kRpm table below, from Apple's drive spec.
//
// Five speed zones cover the 80 tracks; the platter turns slower at the outer
// ones, so the bit-cell rate stays 489.6 kHz. kRpm[zone] = nominal RPM,
// kCellsPerRev[zone] = 60 x 489600 / RPM.
//
// [B] Apple memo "Macintosh versus IIgs Sector Sizes and Two-to-One
// Interleave" (2 May 1988; bitsavers pdf/apple/disk/sony/
// Mac_v_IIgs_sectors.pdf, p. 1, page image): the UniDisk 3.5 and the
// Macintosh run their IWM at 7.8336 MHz, a cell is 2.04248366 us and a
// formatted sector is 762 nybbles; the IIGS runs it at 7.15909, 1.9556 us
// and 792 nybbles. [B] ERS 699-0452-A § 2.3.2 (sheet 5): "489.6k bits/sec
// +/- 0.1%", the first of the two.
// [A] A disk written by a UniDisk 3.5 (robertrico/a2m2053_controller @
// 9eb1d0f, docs/captures/m3 scan7_driveA_caps and scan5_drive2; bits counted
// 2026-12-25): 74692, 68567, 62258, 55976 and 49810 cells on tracks 0, 20,
// 40, 60 and 79, side 0 — this table within 0.2 %; sectors 6106 to 6124
// cells apart, address mark to data mark 160.
// [D] MAME flopimg.cpp:2021 @ mame0289 has 60 / 1.979 us and 6208 cells a
// sector, which is neither machine's: not followed.
constexpr int kSonyCellNumerator = 60 * 489600;
constexpr int kCellsPerSector = 762 * 8;                    // 6096, the memo's
constexpr int kRpm[5]         = {   394,   429,   472,   525,   590 };
constexpr int kCellsPerRev[5] = {
    kSonyCellNumerator / kRpm[0],   // 74 558
    kSonyCellNumerator / kRpm[1],   // 68 475
    kSonyCellNumerator / kRpm[2],   // 62 237
    kSonyCellNumerator / kRpm[3],   // 55 954
    kSonyCellNumerator / kRpm[4],   // 49 789
};

// Per-zone CPU cycles per revolution. The integer division is sensitive to
// ordering: setStandardClock must use the same one.
constexpr int64_t kCyclesPerRev[5] = {
    static_cast<int64_t>(POM2_CPU_CLOCK_HZ) * 60 / kRpm[0],   // 155 745
    static_cast<int64_t>(POM2_CPU_CLOCK_HZ) * 60 / kRpm[1],   // 143 038
    static_cast<int64_t>(POM2_CPU_CLOCK_HZ) * 60 / kRpm[2],   // 130 007
    static_cast<int64_t>(POM2_CPU_CLOCK_HZ) * 60 / kRpm[3],   // 116 883
    static_cast<int64_t>(POM2_CPU_CLOCK_HZ) * 60 / kRpm[4],   // 104 006
};

constexpr int sectorsForTrack35(int track) {
    return 12 - (track / 16);
}
constexpr int zoneForTrack(int track) {
    return std::min(track / 16, 4);
}

// [B] Apple 699-0452-A 800K ERS (1986) App. B, sheet 42 of 47 (page image),
//     "GCR Codeword Table": these 64 entries, but $18, printed DB, a misprint
//     (DB comes again at $24); the 400K drive's 699-0285-A App. B prints BD.
// [D] MAME `flopimg.cpp:967-977 @ mame0289 gcr6fw_tb` — the same.
// Maps 6-bit values to the 8-bit "disk bytes" the IWM writes (always
// has bit 7 set, at most ONE pair of adjacent zero bits: $96 has one —
// the 6-and-2 rule of DOS 3.3 too, sources in DiskFormatMap.h).
// The read-side inverse and decode live in `Sony35Gcr.cpp`
// (`sony35::decodeSectors`).

constexpr uint8_t kGcr6fw[0x40] = {
    0x96, 0x97, 0x9a, 0x9b, 0x9d, 0x9e, 0x9f, 0xa6,
    0xa7, 0xab, 0xac, 0xad, 0xae, 0xaf, 0xb2, 0xb3,
    0xb4, 0xb5, 0xb6, 0xb7, 0xb9, 0xba, 0xbb, 0xbc,
    0xbd, 0xbe, 0xbf, 0xcb, 0xcd, 0xce, 0xcf, 0xd3,
    0xd6, 0xd7, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde,
    0xdf, 0xe5, 0xe6, 0xe7, 0xe9, 0xea, 0xeb, 0xec,
    0xed, 0xee, 0xef, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6,
    0xf7, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

// 3 raw bytes → 4 GCR bytes. [B] The same sheet 42, step 8: "NIBL1 <-A7 A6 B7
// B6 C7 C6", then the low six bits of A, B, C. [D] MAME `flopimg.cpp:512-520
// @ mame0289 gcr6_encode`.
inline uint32_t gcr6Encode(uint8_t va, uint8_t vb, uint8_t vc)
{
    uint32_t r =
        (static_cast<uint32_t>(kGcr6fw[((va >> 2) & 0x30) |
                                       ((vb >> 4) & 0x0c) |
                                       ((vc >> 6) & 0x03)]) << 24) |
        (static_cast<uint32_t>(kGcr6fw[va & 0x3f]) << 16) |
        (static_cast<uint32_t>(kGcr6fw[vb & 0x3f]) <<  8) |
        (static_cast<uint32_t>(kGcr6fw[vc & 0x3f]));
    return r;
}

// [D] MAME `flopimg.cpp:326 @ mame0289 raw_w` — append `n` bit cells (MSB first) from
// `value` to the cell stream. MAME's `size` parameter is dropped: every GCR
// cell has the same period.
inline void rawW(std::vector<uint8_t>& cells, int n, uint32_t value)
{
    for (int i = n - 1; i >= 0; --i) {
        cells.push_back(static_cast<uint8_t>((value >> i) & 1));
    }
}

// Build the bit-cell stream for one (track, head) pair using the
// Sony 800K GCR layout. [B] Fields, order and the running checksum (steps
// 1-7): Apple 699-0452-A 800K ERS (1986) App. B, sheets 40-42 (page images).
// Port of [D] MAME `flopimg.cpp:2019-2107 build_mac_track_gcr` @ mame0289,
// except the sector order and the format byte, which come from the image (see
// the per-sector loop). One bit per cell, total = kCellsPerRev[zone].
// `sectorData`: the track's blocks in physical order (12 x 512 bytes).
void encodeTrackBits(int track, int head, const sony35::GcrFormat& format,
                     const std::array<uint8_t, 12 * 512>& sectorData,
                     std::vector<uint8_t>& cells)
{
    const int zone     = zoneForTrack(track);
    const int sectors  = sectorsForTrack35(track);
    const int cellsRev = kCellsPerRev[zone];
    // What the sectors leave of the turn, before the first one.
    const int pregap   = cellsRev - kCellsPerSector * sectors;

    cells.clear();
    cells.reserve(cellsRev);

    // Prepregap / pregap self-sync (MAME lines 2041-2051). The pattern
    // 0xff3fcf / 0xf3fcff is the two halves of the standard "10 cells
    // per $FF" self-sync run packed into 24-bit chunks.
    const int prepregap = pregap % 48;
    if (prepregap >= 24) {
        rawW(cells, prepregap - 24, 0xff3fcf);
        rawW(cells, 24,             0xf3fcff);
    } else {
        rawW(cells, prepregap,      0xf3fcff);
    }
    for (int i = 0; i < pregap / 48; ++i) {
        rawW(cells, 24, 0xff3fcf);
        rawW(cells, 24, 0xf3fcff);
    }

    // Per-sector loop, in physical order; the address field carries the
    // LOGICAL sector that lives in the slot. The order and the format byte
    // are the FORMAT's, decided from the image (Disk35Image::gcrFormat,
    // sources in Sony35Gcr.h): an Apple II disk is 4:1 with $24 — [B] Apple
    // II Tech Note UniDisk 3.5 #4; [C] UniDisk 3.5 ROM $E7BC / $E3F0-$E460,
    // //c Plus ROM bank 1 $E603 / $E54F-$E598 — a Macintosh one 2:1 with
    // $22 / $02. [D] MAME `apple_gcr_format::load` (ap_dsk35.cpp:372-382
    // @ mame0289) lays EVERY image at 2:1 with $22 / $02, i.e. as a Mac
    // disk; POM2 diverges for an Apple II disk because B and C outrank D.
    auto physicalToLogical = [sectors, &format](int phys) -> int {
        return sony35::sectorInSlot(phys, sectors, format.interleave);
    };

    const uint8_t kSonyFormatByte = format.formatByte;
    for (int s = 0; s < sectors; ++s) {
        const int logicalSec = physicalToLogical(s);

        // 248 cells of self-sync before each sector: what the other fields
        // (88 + 72 + 5688) leave of the memo's 762 nybbles.
        rawW(cells, 8, 0xff);
        for (int i = 0; i < 5; ++i) {
            rawW(cells, 24, 0xff3fcf);
            rawW(cells, 24, 0xf3fcff);
        }

        // Address field (MAME 2059-2066).
        rawW(cells, 24, 0xd5aa96);
        const uint8_t tr  = static_cast<uint8_t>(track);
        const uint8_t sec = static_cast<uint8_t>(logicalSec);
        const uint8_t sid = static_cast<uint8_t>(
            ((tr & 0x40) ? 1 : 0) | (head ? 0x20 : 0));
        const uint8_t fmt = kSonyFormatByte;
        const uint8_t chk =
            static_cast<uint8_t>(tr ^ sec ^ sid ^ fmt);
        rawW(cells, 8, kGcr6fw[tr  & 0x3f]);
        rawW(cells, 8, kGcr6fw[sec & 0x3f]);
        rawW(cells, 8, kGcr6fw[sid & 0x3f]);
        rawW(cells, 8, kGcr6fw[fmt & 0x3f]);
        rawW(cells, 8, kGcr6fw[chk & 0x3f]);
        rawW(cells, 24, 0xdeaaff);

        // Inter-field self-sync: 72 cells, so the data mark comes 160 after
        // the address mark ([A] the UniDisk disk above; MAME 2068-2069: 48).
        rawW(cells, 24, 0xf3fcff);
        rawW(cells, 24, 0xff3fcf);
        rawW(cells, 24, 0xf3fcff);

        // Data field (MAME 2071-2103).
        rawW(cells, 24, 0xd5aaad);
        rawW(cells, 8,  kGcr6fw[sec & 0x3f]);

        const uint8_t* secBytes = sectorData.data() + s * 512;
        // 12 tag bytes come first, as in MAME; zero, since .po has no tag
        // region. 175 groups of 3 bytes: 4 for the tags, the rest the data.
        std::array<uint8_t, 12 + 512 + 1> dataWithTag{};
        std::memcpy(dataWithTag.data() + 12, secBytes, 512);
        // dataWithTag[524] is the implicit `vc = 0` for i==174.

        uint8_t ca = 0, cb = 0, cc = 0;
        for (int i = 0; i < 175; ++i) {
            const uint8_t va = dataWithTag[3 * i + 0];
            const uint8_t vb = dataWithTag[3 * i + 1];
            const uint8_t vc = (i != 174) ? dataWithTag[3 * i + 2] : 0;

            cc = static_cast<uint8_t>((cc << 1) | (cc >> 7));
            const uint16_t suma = static_cast<uint16_t>(ca + va + (cc & 1));
            ca = static_cast<uint8_t>(suma);
            const uint8_t vaX = static_cast<uint8_t>(va ^ cc);
            const uint16_t sumb = static_cast<uint16_t>(cb + vb + (suma >> 8));
            cb = static_cast<uint8_t>(sumb);
            const uint8_t vbX = static_cast<uint8_t>(vb ^ ca);
            if (i != 174) {
                cc = static_cast<uint8_t>(cc + vc + (sumb >> 8));
            }
            const uint8_t vcX = static_cast<uint8_t>(vc ^ cb);

            const uint32_t nb = (i != 174) ? 32u : 24u;
            const uint32_t enc = gcr6Encode(vaX, vbX, vcX);
            rawW(cells, static_cast<int>(nb), enc >> (32 - nb));
        }
        // Running checksum (3 bytes) packed as 4 GCR bytes.
        rawW(cells, 32, gcr6Encode(ca, cb, cc));
        // Data epilogue + pad (MAME 2103).
        rawW(cells, 32, 0xdeaaffff);
    }

    // pregap + N × 6096 is cellsRev exactly, but the prepregap rounding above
    // can leave the stream a few cells off: pad or trim.
    while (static_cast<int>(cells.size()) < cellsRev) {
        cells.push_back(1);     // pad bit (single $FF cell)
    }
    if (static_cast<int>(cells.size()) > cellsRev) {
        cells.resize(static_cast<size_t>(cellsRev));
    }
}

// The same for an image, its blocks read as the guest's drive reads them.
void buildTrackBits(const Disk35Image& img, int track, int head, std::vector<uint8_t>& cells)
{
    if (head >= img.headCount()) { cells.clear(); return; }
    const sony35::GcrFormat format = img.gcrFormat();
    const int sectors = sectorsForTrack35(track);
    std::array<uint8_t, 12 * 512> data{};
    for (int phys = 0; phys < sectors; ++phys) {
        const int logical = sony35::sectorInSlot(phys, sectors, format.interleave);
        img.readBlock(static_cast<uint32_t>(img.blockIndexFor(track, head, logical)),
                      data.data() + phys * 512);
    }
    encodeTrackBits(track, head, format, data, cells);
}

}  // namespace

void Sony35Drive::synthesiseTrack(int track, int head, const sony35::GcrFormat& format,
                                  const std::vector<uint8_t>& blocks, std::vector<uint8_t>& cells)
{
    cells.clear();
    const auto count = static_cast<uint32_t>(blocks.size() / 512);
    if (track < 0 || track >= 80 || blockOf35(track, head, 0, count) < 0) return;
    const int sectors = sectorsForTrack35(track);
    std::array<uint8_t, 12 * 512> data{};
    for (int phys = 0; phys < sectors; ++phys) {
        const int logical = sony35::sectorInSlot(phys, sectors, format.interleave);
        const int block = blockOf35(track, head, logical, count);
        if (block >= 0)
            std::memcpy(data.data() + phys * 512, blocks.data() + static_cast<std::size_t>(block) * 512, 512);
    }
    encodeTrackBits(track, head, format, data, cells);
}

Sony35Drive::Sony35Drive()
{
    for (int z = 0; z < 5; ++z) cyclesPerRevZone_[z] = kCyclesPerRev[z];
    reset();
}

void Sony35Drive::setStandardClock(double hz)
{
    if (!(hz > 0.0) || hz == standardClockHz_) return;
    standardClockHz_ = hz;
    // Same integer ordering as kCyclesPerRev, so the NTSC value reproduces
    // those constants exactly.
    const int64_t clock = static_cast<int64_t>(hz + 0.5);
    for (int z = 0; z < 5; ++z) cyclesPerRevZone_[z] = clock * 60 / kRpm[z];
    invalidateCache();   // the cached transitions are in ticks of the old period
}

bool Sony35Drive::isInserted() const
{
    return image_ && image_->isLoaded();
}

int Sony35Drive::cellsPerRev() const
{
    if (image_ && (image_->kind() == Disk35Image::ImageKind::Moof35 ||
                   image_->kind() == Disk35Image::ImageKind::Moof400k ||
                   image_->kind() == Disk35Image::ImageKind::Woz35))
        if (const auto* cells = image_->originalBitCells(track_, side1_ ? 1 : 0))
            return static_cast<int>(cells->size());
    return kCellsPerRev[zoneForTrack(track_)];
}

int64_t Sony35Drive::cyclesPerRev() const
{
    return cyclesPerRevFor(track_, side1_ ? 1 : 0);
}

int64_t Sony35Drive::cyclesPerRevFor(int track, int head) const
{
    if (image_ && (image_->kind() == Disk35Image::ImageKind::Moof35 ||
                   image_->kind() == Disk35Image::ImageKind::Moof400k ||
                   image_->kind() == Disk35Image::ImageKind::Woz35)) {
        if (const auto* cells = image_->originalBitCells(track, head)) {
            // MOOF's INFO timing is in 125 ns units. The captured bit count
            // defines the length of the loop, including nonstandard tracks.
            const int64_t clock = static_cast<int64_t>(standardClockHz_ + 0.5);
            const int64_t numerator = static_cast<int64_t>(image_->trackPeriod125ns(track, head) ?
                                      image_->trackPeriod125ns(track, head) : cells->size() * image_->bitTiming125ns()) * clock;
            return std::max<int64_t>(1, (numerator + 4000000) / 8000000);
        }
    }
    return cyclesPerRevZone_[zoneForTrack(track)];
}

int64_t Sony35Drive::revolutionAnchor(int64_t seedCycle) const
{
    if (revAnchor_ == kNoAnchor) revAnchor_ = seedCycle;
    return revAnchor_;
}

void Sony35Drive::rebaseAnchorForStep(int fromTrack, uint64_t now)
{
    // The platter is one piece: the head moving to another speed zone does
    // not move the angle under it, only how fast it turns from then on. So
    // the fraction of the turn done at `now` is kept and the anchor recomputed
    // for the new period. [D] MAME `set_rpm` (floppy.cpp:476-483 @ mame0289)
    // only changes `m_rev_time`, which makes MAME's angle JUMP at a zone
    // boundary — POM2 does not follow it there.
    // [B] Apple 699-0452-A 800K ERS (1986) § 2.3.3c "Speed group to speed
    //     group motor Setting Time 152 msec Max" and § 3.4.3.3 (/READY high
    //     ≤ 36 ms for a step inside a zone, ≤ 152 ms across one) — a bound.
    // [F] The speed change is instantaneous here, and /READY does not go
    //     high during the step. The real figure is settled by a tachometer
    //     (sense register $B) capture of an Apple 3.5 Drive stepping across
    //     a zone boundary.
    if (revAnchor_ == kNoAnchor) return;
    const int head = side1_ ? 1 : 0;
    const int64_t oldP = cyclesPerRevFor(fromTrack, head), newP = cyclesPerRevFor(track_, head);
    const int64_t t = static_cast<int64_t>(now);
    if (oldP <= 0 || newP <= 0 || oldP == newP || t < revAnchor_) return;
    const int64_t into = (t - revAnchor_) % oldP;
    revAnchor_ = t - (into * newP + oldP / 2) / oldP;
}

int64_t Sony35Drive::ticksPerRev() const
{
    return cyclesPerRev() * POM2_IWM_TICKS_PER_CPU_CYCLE;
}

void Sony35Drive::invalidateCache() const
{
    cachedTrack_ = -1;
    cachedHead_  = -1;
    cells_.clear();
    transitionCells_.clear();
    cachedCellsPerRev_   = 0;
    cachedCyclesPerRev_  = 0;
}

void Sony35Drive::rebuildTransitionsFromCells() const
{
    transitionCells_.clear();
    transitionCells_.reserve(cells_.size() / 4);
    for (int i = 0; i < static_cast<int>(cells_.size()); ++i) {
        if (cells_[i]) transitionCells_.push_back(i);
    }
}

std::vector<uint8_t> Sony35Drive::debugCellStream() const
{
    if (!isInserted() || track_ < 0 || track_ >= 80) return {};
    ensureCache();
    return cells_;
}

namespace {

}  // namespace

int Sony35Drive::decodeAndCommit(int track, int head) const
{
    // The GCR walk lives in `Sony35Gcr`, shared with the WOZ loader in
    // `Disk35Image`; here is only what is about THIS drive.
    if (!image_ || !image_->isLoaded()) return 0;
    if (cells_.empty()) return 0;
    if (track < 0 || track >= 80) return 0;
    if (head  < 0 || head  >  1)  return 0;

    const auto nib = sony35::nibblesFromCells(cells_);

    int written = 0;
    sony35::decodeSectors(nib, /*expectTrack=*/track,
        [&](int tr, int sideByte, int sec, const uint8_t* data) {
            // Same argument as `expectTrack` (Sony35Gcr.h): the head is where
            // this drive physically IS, and a sector whose address field
            // claims the OTHER side cannot have been written by it. Without
            // this test a garbled side byte commits over the far side's
            // blocks. `ensureCacheFor(track, head)` stamps every address field
            // with `head`: a no-op for well-formed data, like the track filter.
            if (sideByte != head) return;
            ++sectorsDecoded_;
            const int blkIdx = image_->blockIndexFor(tr, head, sec);
            if (blkIdx < 0 ||
                blkIdx >= static_cast<int>(image_->blockCount())) return;
            // Rewriting the same data must not dirty the image.
            uint8_t existing[Disk35Image::kBlockBytes];
            if (image_->readBlock(blkIdx, existing) &&
                std::memcmp(existing, data, Disk35Image::kBlockBytes) == 0) {
                return;
            }
            if (image_->writeBlock(blkIdx, data)) { ++written; ++sectorsCommitted_; }
        });
    return written;
}

void Sony35Drive::writeStart()
{
    // [D] MAME `floppy_image_device::write_start` (floppy.cpp:1261-1279 @ 7870bf4b4a), reached
    // from `iwm_device::write_clock_start` (iwm.cpp:336-344 @ c690a9ed43). The gate
    // `if(!m_image || m_mon) return;` (floppy.cpp:1263-1264 @ 7870bf4b4a): no medium or
    // motor stopped means no write at all. The LATCH of the destination
    // (`m_write_cyl = m_cyl; m_write_ss = m_ss;`, floppy.cpp:1273-1274 @ 7870bf4b4a) that
    // `write_do_flush` commits to (floppy.cpp:1345 @ 7870bf4b4a): a phase strobe
    // reaches `seekPhaseW` without flushing the IWM, so without the latch a
    // head step before the flush splices one track's bits into the next.
    writeCursorTick_ = INT64_MIN;   // a new arc: no cursor to continue
    writeVoid_ = !isInserted() || !motorOn_;      // a write to nothing, to its end
    if (writeVoid_) { writeActive_ = false; return; }
    writeActive_ = true;
    writeTrack_  = track_;
    writeHead_   = side1_ ? 1 : 0;
    writeAnchorTick_ = revAnchor_ == kNoAnchor ? INT64_MIN : revAnchor_ * POM2_IWM_TICKS_PER_CPU_CYCLE;
    // Not stamped here: the IWM enters write mode with nothing to write too
    // (an underrun); the Disk Inspector's write mark is writeFlux's.
}

void Sony35Drive::writeFlux(int64_t startTick, int64_t endTick,
                            const int64_t* fluxes, int count,
                            int64_t revStartTick, int64_t bitPeriodTicks)
{
    if (!isInserted() || writeVoid_) return;
    // The destination latched by `writeStart`. A caller that never armed one
    // (a bench test splicing a track by hand) gets the live head position.
    const int trk  = writeActive_ ? writeTrack_ : track_;
    const int head = writeActive_ ? writeHead_  : (side1_ ? 1 : 0);
    // And the angle it was aimed with (writeAnchorTick_).
    if (writeActive_) {
        if (writeAnchorTick_ == INT64_MIN) writeAnchorTick_ = revStartTick;
        revStartTick = writeAnchorTick_;
    }
    if (trk < 0 || trk >= 80) return;
    if (image_->isWriteProtected()) return;
    // The Disk Inspector's write mark: a window with flux in it.
    if (count > 0) headTrail_.on(trailMedia()).stamp(trk * 2 + head, true, true);
    ensureCacheFor(trk, head);
    if (cells_.empty() || cachedCellsPerRev_ <= 0 ||
        cachedCyclesPerRev_ <= 0) {
        return;
    }
    if (endTick <= startTick || count < 0 || count > (1 << 20) || (count && !fluxes)) return;
    if (image_->isBitstream()) {
        const int64_t period = int64_t(cachedCyclesPerRev_) * POM2_IWM_TICKS_PER_CPU_CYCLE;
        const uint32_t ticks = image_->trackPeriod125ns(trk, head) ? image_->trackPeriod125ns(trk, head) :
            uint32_t((int64_t(cachedCyclesPerRev_) * 8000000 + int64_t(standardClockHz_ / 2)) / int64_t(standardClockHz_));
        const int64_t begin = uint64_t(endTick) - uint64_t(startTick) > uint64_t(period) ? endTick - period : startTick;
        const int64_t rel = ((begin % period - revStartTick % period) % period + period) % period;
        const int64_t origin = (rel * ticks + period / 2) / period;
        const int64_t end = origin + ((endTick - begin) * ticks + period / 2) / period;
        std::vector<int64_t> transitions;
        transitions.reserve(size_t(count));
        for (int i = 0; i < count; ++i)
            if (fluxes[i] >= begin && fluxes[i] < endTick)
                transitions.push_back(origin + ((fluxes[i] - begin) * ticks + period / 2) / period);
        if (image_->writeFlux125ns(trk, head, origin, end, transitions.data(), int(transitions.size()), ticks))
            invalidateCache();
        return;
    }

    int           n      = cachedCellsPerRev_;
    // Same timeline as the read side: IWM ticks (CpuClock.h).
    const int64_t period = static_cast<int64_t>(cachedCyclesPerRev_) *
                           POM2_IWM_TICKS_PER_CPU_CYCLE;
    // The controller's bit period. It is NOT the medium's cell period: the
    // IWM lays one bit every `2 × half_window_size()` ticks ([D] MAME iwm.cpp:335-347 @ mame0289
    // → 14/16/28/32) while an outer-zone Sony cell is period/n = 14.62 ticks
    // wide. Rounding each flux stamp onto the cell grid would fold two
    // consecutive bits into one cell every ~23 bits and make the sector
    // unreadable, so bits are laid one after another, by counting.
    // A caller with no controller behind it (a bench harness splicing a
    // track it encoded itself) hands us stamps that ARE on the medium's cell
    // grid; `period / n` truncates 14.62 to 14 and counting would drift a cell
    // every 23 bits, so that case keeps the exact grid mapping.
    const bool    countBits = bitPeriodTicks > 0;
    const int64_t bitTicks  = countBits ? bitPeriodTicks
                                        : std::max<int64_t>(1, period / n);

    // Map tick → cell index inside one revolution (anchored on
    // `revStartTick`). Only the START of an arc uses this; every bit after
    // it is placed by counting, not by time.
    auto cycleToCell = [&](int64_t cy) -> int {
        int64_t rel = cy - revStartTick;
        rel %= period;
        if (rel < 0) rel += period;
        int cell = static_cast<int>(
            (rel * n + period / 2) / period);
        if (cell >= n) cell -= n;
        return cell;
    };

    // A continuous write reaches us as several windows (`IWMDevice::
    // flushWrite`). Re-anchoring each one on its start tick would make them
    // overlap, because bits advance at `bitTicks` and the anchor at the cell
    // period: a window that abuts the previous one continues its arc.
    const bool continued = writeCursorTick_ == startTick;
    int cellStart = continued ? writeCursorCell_ : cycleToCell(startTick);

    // How many bit cells the controller laid down in this window. On the
    // grid-anchored path the window is measured on the medium's own grid,
    // so the span is the arc between its two cell indices.
    int64_t span;
    if (countBits) {
        span = (endTick - startTick + bitTicks / 2) / bitTicks;
    } else if (endTick - startTick >= period) {
        span = n;
    } else {
        const int cellEnd = cycleToCell(endTick);
        span = (cellEnd - cellStart + n) % n;
    }
    if (span < 0) span = 0;
    if (!continued) { writeArcTick_ = startTick; writeArcBits_ = 0; writeArcWhole_ = !countBits; }

    // A write of a whole turn or more leaves nothing of the old track: the
    // track is now as many cells as the controller lays in one turn, 77878 at
    // 14 ticks against the nominal 74558 of zone 0. Kept at the nominal count,
    // the write would end ~3300 cells away from the head's real angle.
    // [C] //c Plus ROM bank 1 (roms/apple2cp.rom) and the UniDisk 3.5 ROM
    // (roms/unidisk.bin) format a track in one write longer than a turn
    // (81427 bits on the UniDisk's track 0); the //c Plus checks it at once
    // from where the head is ($ECCF), and a wrong angle fails FORMAT with $27.
    // Pinned by `iicplus_format35` and `unidisk_control`.
    if (countBits && writeArcBits_ + span >= (period + bitTicks / 2) / bitTicks) {
        writeArcWhole_ = true;
        const int turn = static_cast<int>((period + bitTicks / 2) / bitTicks);
        if (turn != n) {
            const int     old  = n;
            const int64_t from = cellStart - writeArcBits_;   // of the arc, old grid
            n = turn;
            const int arcCell = cycleToCell(writeArcTick_);
            std::vector<uint8_t> next(static_cast<std::size_t>(turn), 0);
            // What earlier windows of this same write laid, as far as the turn goes.
            for (int64_t j = std::max<int64_t>({0, writeArcBits_ + span - turn, writeArcBits_ - old});
                 j < writeArcBits_; ++j)
                next[static_cast<std::size_t>((arcCell + j) % turn)] =
                    cells_[static_cast<std::size_t>(((from + j) % old + old) % old)];
            cells_ = std::move(next);
            cachedCellsPerRev_ = turn;
            cellStart = static_cast<int>((arcCell + writeArcBits_) % turn);
        }
    }

    if (span >= n) {
        // A full revolution or more — clobber everything.
        std::fill(cells_.begin(), cells_.end(), 0);
    } else {
        for (int64_t k = 0; k < span; ++k)
            cells_[static_cast<std::size_t>((cellStart + k) % n)] = 0;
    }

    // Splice in the new flux transitions, one bit cell per controller bit.
    for (int i = 0; i < count; ++i) {
        // A stamp before its own window (a damaged session's) has no cell in it.
        if (fluxes[i] < startTick) continue;
        if (!countBits) {
            // Grid-anchored: the stamp names its own cell exactly.
            cells_[static_cast<std::size_t>(cycleToCell(fluxes[i]))] = 1;
            continue;
        }
        // The IWM's flux is half a bit into its cell: round DOWN, or the last
        // one of a window lands in the next window's first cell, erased by it.
        const int64_t k = (fluxes[i] - startTick) / bitTicks;
        // Past a turn, the head writes over the start of its own write.
        if (k < span - n || k >= span) continue;
        cells_[static_cast<std::size_t>((cellStart + k % n) % n)] = 1;
    }

    writeArcBits_   += span;
    writeCursorTick_ = endTick;
    writeCursorCell_ = static_cast<int>((cellStart + span % n) % n);

    rebuildTransitionsFromCells();
    decodeAndCommit(trk, head);
}

void Sony35Drive::ensureCache() const
{
    ensureCacheFor(track_, side1_ ? 1 : 0);
}

void Sony35Drive::ensureCacheFor(int track, int head) const
{
    if (cachedTrack_ == track && cachedHead_ == head && !cells_.empty()) {
        return;
    }
    cells_.clear();
    transitionCells_.clear();
    cachedCellsPerRev_   = 0;
    cachedCyclesPerRev_  = 0;
    cachedTrack_ = track;
    cachedHead_  = head;
    if (!isInserted()) return;
    if (track < 0 || track >= 80) return;
    if (image_->kind() == Disk35Image::ImageKind::Moof1440k ||
        image_->kind() == Disk35Image::ImageKind::Raw1440k ||
        image_->kind() == Disk35Image::ImageKind::TwoImg1440k) return;

    // The same three kinds as cellsPerRev() / cyclesPerRevFor(): a Woz35
    // track has its captured cells too. A track the capture does NOT have
    // (TMAP $FF: a blank or partial image) gets a zone-sized blank, as those
    // two fall back to the zone: on an empty cache writeFlux() returns
    // silently, and formatting a blank track would never take.
    if (image_->kind() == Disk35Image::ImageKind::Moof35 ||
        image_->kind() == Disk35Image::ImageKind::Moof400k ||
        image_->kind() == Disk35Image::ImageKind::Woz35) {
        if (const auto* original = image_->originalBitCells(track, head))
            cells_ = *original;
        else if (head < image_->headCount())  // a single-sided 400K has no head 1
            cells_.assign(size_t(kCellsPerRev[zoneForTrack(track)]), 0);
    } else if (image_->isBitstream()) {
        cells_.assign(size_t(kCellsPerRev[zoneForTrack(track)]), 0);
    } else {
        buildTrackBits(*image_, track, head, cells_);
    }
    cachedCellsPerRev_  = static_cast<int>(cells_.size());
    cachedCyclesPerRev_ = cyclesPerRevFor(track, head);
    rebuildTransitionsFromCells();
}

int64_t Sony35Drive::nextTransition(int64_t fromTick,
                                    int64_t revStartTick) const
{
    // A stopped platter passes no flux under the head. [D] MAME
    // floppy.cpp:1177-1178 @ mame0289: `if(!m_image || m_mon) return
    // attotime::never;`. Every firmware strobes MotorOn (register 2) before it
    // reads ([C] //c Plus ROM bank 1 $E9C5-$EA02; 341-0438-A card $D582), and
    // the /ENBL-high preset stops it (monW). The IWM then shifts its noise
    // (IWMDevice::noiseTransition), as for an empty drive. Pinned by
    // `sony35_iwm_read_path` (motor-off case).
    if (!motorOn_) return INT64_MAX;
    if (image_) {
        const int head = side1_ ? 1 : 0;
        if (const auto* events = image_->originalFluxTicks(track_, head)) {
            if (events->empty()) return INT64_MAX;
            const int64_t period = cyclesPerRevFor(track_, head) * POM2_IWM_TICKS_PER_CPU_CYCLE;
            const uint32_t sourcePeriod = image_->trackPeriod125ns(track_, head);
            const int64_t rel = fromTick - revStartTick;
            const int64_t revolution = rel >= 0 ? rel / period : -((-rel + period - 1) / period);
            const int64_t pos = rel - revolution * period;
            auto time = [&](uint32_t tick) { return (int64_t(tick) * period + sourcePeriod / 2) / sourcePeriod; };
            const auto event = std::upper_bound(events->begin(), events->end(), pos,
                [&](int64_t value, uint32_t tick) { return value < time(tick); });
            return revStartTick + revolution * period + (event == events->end() ? period + time(events->front()) : time(*event));
        }
    }
    ensureCache();
    if (transitionCells_.empty()) return INT64_MAX;

    // IWM ticks, seven per CPU cycle (CpuClock.h). CPU-cycle resolution would
    // quantise a 2.02-cycle cell to 2 or 3 whole cycles, and the IWM's window
    // walker would lose the byte boundary within a sector.
    const int64_t period = static_cast<int64_t>(cachedCyclesPerRev_) *
                           POM2_IWM_TICKS_PER_CPU_CYCLE;
    const int     ncells = cachedCellsPerRev_;
    if (period <= 0 || ncells <= 0) return INT64_MAX;

    // Cell 0 was under the head at `revStartTick`.
    int64_t rel = fromTick - revStartTick;
    int64_t revIdx = rel >= 0 ? (rel / period) : -((-rel + period - 1) / period);
    int64_t relInRev = rel - revIdx * period;
    if (relInRev < 0) { relInRev += period; --revIdx; }

    // The next transition STRICTLY after `fromTick`: `cellTime > relInRev`.
    auto cycleForCell = [period, ncells](int cellIdx) -> int64_t {
        // period × cellIdx stays inside 64-bit: period ≤ ~1.1 M ticks,
        // ncells ≤ ~77 k.
        return (static_cast<int64_t>(cellIdx) * period) / ncells;
    };

    int lo = 0, hi = static_cast<int>(transitionCells_.size());
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (cycleForCell(transitionCells_[mid]) > relInRev) hi = mid;
        else                                                lo = mid + 1;
    }

    if (lo < static_cast<int>(transitionCells_.size())) {
        return revStartTick + revIdx * period + cycleForCell(transitionCells_[lo]);
    }
    // No transition left in this revolution — first event of the next.
    return revStartTick + (revIdx + 1) * period + cycleForCell(transitionCells_[0]);
}

void Sony35Drive::reset(bool newMechanism)
{
    // The spin loop only stops on an explicit motor(false) (DiskIICard::reset
    // has the same guard).
    if (motorOn_ && sound_) sound_->motor(false, image_ && image_->isLoaded());
    motorOn_       = false;
    if (writeActive_) writeVoid_ = true;
    writeActive_     = false;
    writeCursorTick_ = INT64_MIN;
    side1_         = false;
    sel_           = false;
    // [B] Apple Peripheral Interface Guide 072-0213F, disk drive port:
    // no RESET line. Controller reset sends neither a step, nor a
    // direction command, nor an eject: the head's track, the direction
    // latch and the eject latch are the drive's own state, set only
    // by a command strobe. Only replacing the machine discards them.
    // [D] MAME src/devices/imagedev/floppy.cpp @ mame0289: `m_dir(0)` is
    // the CONSTRUCTOR's initialiser (:290, a new drive); neither
    // floppy_image_device::device_reset (:603-618) nor
    // mac_floppy_device::device_reset (:3221-3227) touches `m_dir`.
    if (newMechanism) {
        track_ = 0;   // [B] ERS 699-0452-A § 3.5.3, sheet 36 (page image): at power on the drive seeks track 0
        directionIn_ = false;
        ejectAt_ = kNoAnchor;
        dskchg_ = isInserted();
    }
    phases_        = 0;
    prevPhases_    = 0;
    revAnchor_     = kNoAnchor;   // the spindle stopped
}

void Sony35Drive::setImage(Disk35Image* image)
{
    // image_ is the drive *slot*, a stable instance owned by
    // EmulationController; media changes go through `notifyMediaChange()`.
    image_ = image;
    if (writeActive_) writeVoid_ = true;      // the rest of it is not the next disk's
    writeActive_     = false;
    writeCursorTick_ = INT64_MIN;
    revAnchor_       = kNoAnchor;   // another disk: its own angle
    invalidateCache();
}

void Sony35Drive::notifyMediaChange()
{
    ejectAt_      = kNoAnchor;    // /CSTIN moved: the EJECT latch falls
    dskchg_       = image_ && image_->isLoaded();
    // The medium under the head changed: any write arc in flight is void,
    // and the new disk's angle is its own.
    if (writeActive_) writeVoid_ = true;      // the rest of it is not the next disk's
    writeActive_     = false;
    writeCursorTick_ = INT64_MIN;
    revAnchor_       = kNoAnchor;
    invalidateCache();
    pom2::log().info(
        "Sony35",
        std::string("media change ") +
            ((image_ && image_->isLoaded()) ? image_->path() : "(empty)"));
}

void Sony35Drive::monW(bool enableHigh)
{
    // /ENBL low (enable) starts nothing: the motor is a CA/LSTRB command, and
    // the //c+ probes /MOTORON on the external Sony before issuing MotorOn
    // (register 2). Started on /ENBL, the drive passes for a SmartPort device.
    // /ENBL high (disable) presets the latches:
    // [B] Apple 699-0452-A 800K ERS (1986), page images: sheet 18 § 3.2.2
    //     "When the /ENBL is high (drive disabled) ... the control latches
    //     are preset to their indicated state"; § 3.2.4.1 "When /ENBL is high
    //     /DIRTN is set to zero"; sheet 19 § 3.2.4.3 "When /ENBL is high,
    //     /MOTORON is set to high".
    // [C] //c Plus ROM bank 1 (roms/apple2cp.rom): mode $0F, timer off
    //     ($E4FB/$E506); every call ends with BIT $C0E8 ($E4A7), so /ENBL
    //     rises at once; the next call reads /MOTORON and strobes MotorOn when
    //     it reads 1 ($E9C5-$EA02). MotorOff is strobed only by the eject
    //     routine ($E8A8). The 341-0438-A card does the same (MotorOn at
    //     card $D582, MotorOff only before EjectOn at $ED15-$ED25). Without
    //     the preset a //c Plus drive turned for good after its first access.
    // [D] MAME mac_floppy_device::mon_w (floppy.cpp:3417-3420 @ mame0289)
    //     ignores the line.
    // [F] The platter coasts: the angle (revAnchor_) is kept, so a drive
    //     enabled again a few milliseconds later reads on from where it is,
    //     and /READY does not wait for a spin-up. Settled by: a /TACH and
    //     /READY capture across a //c Plus block boundary.
    if (!enableHigh || !enablePresets_) return;
    if (motorOn_) {
        if (sound_) sound_->motor(false, isInserted());
        headTrail_.on(trailMedia()).stamp(trailPos(), motorOn_, false);
        motorOn_ = false;
    }
    directionIn_ = false;
}

void Sony35Drive::ssW(bool side1)
{
    if (side1_ != side1) {
        headTrail_.on(trailMedia()).stamp(trailPos(), motorOn_, false);   // the side it leaves
        side1_ = side1;
        invalidateCache();
    }
}

void Sony35Drive::setSel(bool sel)
{
    sel_ = sel;
}

uint8_t Sony35Drive::regSelect() const
{
    // MAME: `m_reg = (phases & 7) | (m_actual_ss ? 8 : 0)` — bit 3 is
    // the HEAD-SELECT line (ssW / MIG HDSEL), NOT the IWM drive-select: from
    // SEL, the head-1 bank (disk present, WP, track 0…) would only be
    // addressable while switching the active drive.
    uint8_t r = (phases_ & (kBitCA2 | kBitCA1 | kBitCA0));
    if (side1_) r |= 0x08;
    return r;
}

void Sony35Drive::seekPhaseW(uint8_t phases, uint64_t emuCycles, bool enabled)
{
    // [D] MAME `mac_floppy_device::seek_phase_w` (floppy.cpp:3317 @ mame0289):
    // the strobe fires on LSTRB's rising edge only; the IWM is free to change
    // CA0/CA1/CA2 while LSTRB is held.
    prevPhases_ = phases_;
    phases_     = static_cast<uint8_t>(phases & 0x0F);
    lastStrobeCycle_ = emuCycles;
    if (!ejectLatch(emuCycles)) ejectAt_ = kNoAnchor;   // ran out
    const bool lstrbWasLow = !(prevPhases_ & kBitLSTRB);
    const bool lstrbNowHi  =  (phases_     & kBitLSTRB);
    if (lstrbWasLow && lstrbNowHi && enabled) {
        strobeWriteRegister(regSelect());
    }
}

void Sony35Drive::emitInsertClick(bool inserting)
{
    if (sound_) sound_->latch(inserting);
}

void Sony35Drive::completeEject()
{
    if (!image_) return;
    image_->eject();
    // The flux left with the disk, and the cache is keyed on track and side
    // alone: it would keep serving it until the head moved.
    invalidateCache();
    ejectAt_ = kNoAnchor;   // the rising edge of /CSTIN
    dskchg_ = false;
    revAnchor_ = kNoAnchor;
    if (writeActive_) writeVoid_ = true;
    writeActive_     = false;
    writeCursorTick_ = INT64_MIN;
    emitInsertClick(false);
    pom2::log().info("Sony35", "eject requested by host");
}

void Sony35Drive::queueEjectWriteBack(Disk35Image::PendingWriteBack&& pending)
{
    ejectPending_ = true;
    const std::string path = pending.path;
    std::weak_ptr<int> alive = aliveToken_;
    writeBackSink_->submit(
        std::move(pending),
        [this, alive, path](bool ok, const std::string& err) {
            // The completion arrives under the machine lock but possibly a
            // slot rebuild later: an expired token means this drive died
            // with its card.
            if (alive.expired()) return;
            ejectPending_ = false;
            // Only if the SAME medium is still in the bay — a mount that
            // landed while the commit ran owns the drive now. Compared by
            // path (EmulationController's eject35Round compares the mount
            // id): safe because `mount35` drains this queue while an eject
            // is pending, so a same-file remount cannot land in between.
            if (!image_ || !image_->isLoaded() || image_->path() != path)
                return;
            if (!ok) {
                image_->restoreDirty();
                pom2::log().warn("Sony35", "eject refused: " + err);
                return;
            }
            // A block written while the queued commit ran re-dirtied the
            // medium after the capture. This callback runs under the machine
            // lock, which must not be held across file I/O, so the new capture
            // (the WHOLE image) goes back on the queue and the medium stays
            // until it lands.
            if (auto late = image_->takeWriteBack(); late.valid) {
                queueEjectWriteBack(std::move(late));
                return;
            }
            completeEject();
        });
}

void Sony35Drive::strobeWriteRegister(uint8_t reg)
{
    static const bool trace = std::getenv("POM2_TRACE_IWM_SENSE") != nullptr;
    if (trace)
        std::fprintf(stderr, "[STROBE] drv=%p reg=%X motor=%d trk=%d\n",
                     static_cast<const void*>(this), reg, motorOn_ ? 1 : 0,
                     track_);
    // Decode per the table at the top of this file. Traps: 0x3 is EjectOff,
    // not MotorOff (0x6); 0x8/0x9 are not head selects (the head is the ssW
    // LINE, not a register).
    switch (reg) {
        case 0x0: directionIn_ = false; break;       // DirNext: step toward cyl+1 (inward, away from track 0)
        case 0x1: {                                   // StepOn
            bool moved = false;
            const int from = trailPos();
            if (directionIn_ && track_ > 0)  {
                --track_; invalidateCache(); moved = true;
            }
            if (!directionIn_ && track_ < 79) {
                ++track_; invalidateCache(); moved = true;
            }
            if (moved) rebaseAnchorForStep(from / 2, lastStrobeCycle_);
            // Fire one mechanical-step sound per *actual* track motion
            // — head bumps at track 0 or 79 make none ([E]; settled by a recording of a drive
            // stepped against its stop). Stamp with the IWM strobe cycle so the
            // FloppySoundDevice can measure step cadence in emulated
            // time (parity with DiskIICard::seekPhaseW).
            if (moved && sound_) sound_->step(track_, lastStrobeCycle_);
            if (moved) headTrail_.on(trailMedia()).step(from, trailPos(), motorOn_, false, 2);
            break;
        }
        case 0x2:                                     // MotorOn
            if (!motorOn_ && sound_) {
                sound_->motor(true, image_ && image_->isLoaded());
            }
            // Spin-up: the disk starts turning here (revolutionAnchor) —
            // unless it is still coasting from a disable (monW), which kept
            // its angle; only MotorOff, a reset or a medium change drop it.
            if (!motorOn_ && revAnchor_ == kNoAnchor)
                revAnchor_ = static_cast<int64_t>(lastStrobeCycle_);
            motorOn_ = true;
            break;
        case 0x3: break;                              // EjectOff — no-op (MAME)
        case 0x4: directionIn_ = true;  break;        // DirPrev: step toward cyl-1 (track 0)
        case 0x6:                                     // MotorOff
            if (motorOn_ && sound_) {
                sound_->motor(false, image_ && image_->isLoaded());
            }
            headTrail_.on(trailMedia()).stamp(trailPos(), motorOn_, false);
            motorOn_ = false;
            revAnchor_ = kNoAnchor;   // the disk coasts to a stop
            break;
        case 0x7:                                      // EjectOn
            ejectAt_ = static_cast<int64_t>(lastStrobeCycle_);
            if (image_ && image_->isLoaded() && !ejectPending_) {
                if (ejectHandler_) { ejectHandler_(); break; }
                // A host eject is committing this medium unlocked: its
                // capture left the medium clean, so the code below would
                // eject at once and leave a failing host commit nothing to
                // restore. Hold the request; the host eject settles it
                // (reserveHostEject).
                if (hostEjectReserved_) {
                    guestEjectHeld_ = true;
                    break;
                }
                // Flush before dropping the image: Disk35Image::eject() clears
                // blocks_ + dirty_ with no file write (EmulationController::
                // eject35 does the same for the UI).
                //
                // Two-phase, because THIS path runs on the CPU worker inside
                // `stateMutex` (the IWM strobed it), never to be held across
                // file I/O. Phase 1 is a memcpy; the host's sink commits it
                // with the lock released. A drive with no sink (headless,
                // tests) writes inline: nothing else is waiting on a lock.
                Disk35Image::PendingWriteBack pending = image_->takeWriteBack();
                if (pending.valid && writeBackSink_) {
                    // Queued, NOT saved. The medium stays in the bay until
                    // the sink reports: a commit that fails (disk full,
                    // read-only parent) must refuse the eject, as the
                    // sinkless branch below does, or the writes are lost.
                    queueEjectWriteBack(std::move(pending));
                    break;
                }
                if (pending.valid) {
                    std::string err;
                    if (!Disk35Image::commitWriteBack(std::move(pending),
                                                      err)) {
                        image_->restoreDirty();
                        pom2::log().warn("Sony35", "eject refused: " + err);
                        break;
                    }
                }
                completeEject();
            }
            break;
        case 0x9: break;                              // MFMModeOn — GCR-only drive
        case 0xC: dskchg_ = true; break;   // nothing the sense shows (see dskchg_)
        case 0xD: break;                              // GCRModeOn — already GCR
        default:
            // Unmapped register — MAME logs but does nothing.
            break;
    }
}

bool Sony35Drive::senseR(uint64_t nowCycles) const
{
    const uint8_t reg = regSelect();
    const bool    v   = senseValue(reg, nowCycles);
    // Diagnostic: POM2_TRACE_IWM_SENSE=1 logs each (register, value) CHANGE
    // only, since the firmware polls sense in tight loops.
    static const bool trace = std::getenv("POM2_TRACE_IWM_SENSE") != nullptr;
    if (trace) {
        static const void* lastDrive = nullptr;
        static int lastReg = -1, lastV = -1;
        if (this != lastDrive || reg != lastReg || static_cast<int>(v) != lastV) {
            std::fprintf(stderr,
                         "[SENSE] drv=%p reg=%X v=%d motor=%d disk=%d trk=%d\n",
                         static_cast<const void*>(this), reg, v ? 1 : 0,
                         motorOn_ ? 1 : 0,
                         (image_ && image_->isLoaded()) ? 1 : 0, track_);
            lastDrive = this; lastReg = reg; lastV = v;
        }
    }
    return v;
}

// High from the strobe until the disk leaves, or 2 s: the ERS's maximum, and
// about what the A2M2053 unit takes (table at the top of this file).
bool Sony35Drive::ejectLatch(uint64_t nowCycles) const
{
    const int64_t now = static_cast<int64_t>(nowCycles);
    return ejectAt_ != kNoAnchor && now >= ejectAt_ &&
           now - ejectAt_ < static_cast<int64_t>(2.0 * standardClockHz_);
}

bool Sony35Drive::senseValue(uint8_t reg, uint64_t nowCycles) const
{
    // [D] MAME `mac_floppy_device::wpt_r`, floppy.cpp:3242-3315 @ mame0289 — raw line
    // level per register (see the table at the top of this file). Divergence:
    // 0x3 is the eject latch and not MAME's disk change.
    switch (reg) {
        case 0x0:                                       // DIRTN
            return directionIn_;                        // 1 after DirPrev
        case 0x1:                                       // step done
            return true;
        case 0x2:                                       // /MOTORON — 0 = running
            return !motorOn_;
        case 0x3:                                       // EJECT latch
            return ejectLatch(nowCycles);
        case 0x4:                                       // index pulse (MFM-only)
        case 0xC:
            return false;
        case 0x5:                                       // superdrive capable
            return false;                               // 800K GCR drive
        case 0x6:                                       // double-sided
            // [B] Apple 699-0452-A Table 1 and §§ 3.2.4.6-8 (sheets 17,
            // 19, page images). /SINGLE SIDE high for two sides, /DRVIN
            // low for a connected drive. /CSTIN can also be low with an
            // empty mechanism in the disk-in position. Here it follows media.
            return true;                                // 800K = 2 heads
        case 0x7:                                       // "drive exists" (MAME: false)
            return false;
        case 0x8:                                       // disk present — 1 = NO disk
            return !(image_ && image_->isLoaded());
        case 0x9:                                       // /WRTPRT — 1 = not protected
            // [B] 699-0452-A § 3.2.4.9 (sheet 20, page image). Low for
            // a protected disk or an empty drive. Without it the firmware
            // cannot see a protected image and its writes are silently dropped.
            // [A] A2M2053 M1 captures (audit 2026-12-20).
            return isInserted() && !image_->isWriteProtected();
        case 0xA:                                       // NOT track 0
            // [B] 699-0452-A § 3.2.4.10 (sheet 20, page image). /TK0
            // latches the sensor outside power save. POM2 reads position
            // directly and has no separate power-save latch.
            return track_ != 0;
        case 0xB: {                                     // tachometer
            // MAME floppy.cpp:3293-3301 @ mame0289: 120 inversions per rotation while a
            // disk spins, and FALSE with no medium or the motor stopped.
            // [B] Apple 699-0452-A 800K ERS (1986) § 3.2.4.11 (sheet 20,
            //     page image) "/TACH …
            //     Number of pulse per rotation: 60" and Inside Macintosh
            //     Hardware chapter (preliminary, 1985-02-11) p. 27 (OCR):
            //     "60 pulses for each rotation of the drive motor".
            // [A] a2m2053_controller: 392 rpm is 392.93 Hz on the scope, 60 a
            //     turn. With the motor off its line rests at either level
            //     (docs/build_log/m1.md); 0 here.
            // [B] Both that sheet and 699-0321 sheet 21 give 60 pulses
            // and ±0.2% (STD). Scale the disk angle: 60 truncated periods
            // would leave the remainder on one pulse.
            // [A] robertrico/a2m2053_controller @ 9eb1d0f7, docs/build_log/m2.md
            // step 1: 48.9% duty on one drive at track 0. [F] POM2 rounds
            // to 50% in every zone and starts high at cell zero. Compare
            // /TACH against an address mark for the absolute phase.
            if (!isInserted() || !motorOn_) return false;
            const int64_t rev = cyclesPerRev();
            if (rev <= 0) return false;
            // Do not seed an old snapshot's missing anchor on a SENSE read.
            // A rebase may place the anchor just before cycle zero.
            uint64_t elapsed = nowCycles;
            if (revAnchor_ != kNoAnchor && nowCycles)
                elapsed -= static_cast<uint64_t>(revAnchor_);
            const auto turn = static_cast<uint64_t>(rev);
            const auto halfPeriod = (elapsed % turn) * 120 / turn;
            return (halfPeriod & 1) == 0;
        }
        case 0xD:                                       // MFM mode active
            return false;                               // GCR only
        case 0xE:                                       // /READY — 0 = ready
            // [B] Apple 699-0452-A 800K Double-Sided ERS (1986) § 3.2.4.12
            //     (sheets 17, 20, page images) — "/READY is a zero when the head position is
            //     settled on desired track, motor is at the desired speed,
            //     and a diskette is in the drive"; its Table 1 puts /READY at
            //     SEL CA2 CA1 CA0 = 1110, this register. So: a medium AND
            //     the spindle. [A] a2m2053_controller: 1 with a disk in and
            //     the motor off (m1), 0 after MotorOn (m2). [D] MAME's m_ready follows mon_w too.
            // [C] //c+ ROM (roms/apple2cp.rom, bank 1, read 2026-12-10): its
            //     three /READY waits ($E4C7, no timeout, from $E0C1, $E7C4 and the seek at $EA7A)
            //     come after $E9C5, which reads /MOTORON (reg 2) and strobes MotorOn when it reads
            //     1 — the motor is on before any wait (it never strobes
            //     MotorOff and then waits). iicplus_boot35 boots both the
            //     protected and the writable medium with this gate.
            // [F] Spin-up (ERS sheet 28 § 3.4.4: READY ≤ 600 ms after MOTORON,
            //     ≤ 1.0 s after disk-in) and the step settle (sheet 27
            //     § 3.4.3.3; both page images) take no time here. [A] One
            //     800K drive: 79 tracks in about 0.49 s, /READY wait included,
            //     so about 6.2 ms a track; /READY low "within 2 s" of MotorOn
            //     (a time-out, not a measure). Source: robertrico/
            //     a2m2053_controller, milestone 2 notes. Settled by: a timed
            //     /READY capture on an Apple 3.5 Drive.
            // Pinned by smartport_35_smoke (testSony35MotorStrobe).
            return !(image_ && image_->isLoaded() && motorOn_);
        case 0xF:                                       // REVISED
            // [A] One 800K unit: REVISED high, SUPERDRIVE (0x5) low, read
            //     on the A2M2053 controller's drive (robertrico/
            //     a2m2053_controller @ 9eb1d0f7, as cited in docs/audits/
            //     bug-hunt-2026-12-20.md, "Sony 800K sense lines").
            // [B] Every 800K drive answers so: Apple 699-0452-A 800K ERS
            //     (1986) § 3.2.4.13, sheet 20 (page image): "When REVISED is a
            //     one, the drive Part No. will be 699-0326 or when REVISED is
            //     a zero, the drive Part No. will be 699-0285" (the 400K one).
            return true;
        default:
            return true;
    }
}

// ─── Snapshot / rewind ────────────────────────────────────────────────────
// See the header for the contract (mechanism only, media excluded).

namespace {
constexpr uint32_t kSonySnapMagic   = 0x594E4F53u;   // 'SONY'
/// Written as version 1 on purpose. The revolution anchor is an optional TAIL
/// after the v1 fields, present only while the disk turns: v1.3.0 and older
/// check `version <= 1` and a minimum length, and ignore what follows
/// (`loadSnapshotState` @ v1.3.0, and its commit=false probe in
/// MemorySnapshotValidation.cpp), so they load this record. A version 2 would
/// make them refuse every session and snapshot, since the //c Plus hub's
/// internal drive is in every MEX. Pinned by `smartport_35_smoke` (a
/// v1-shaped reader takes the new record).
constexpr uint16_t kSonySnapVersion = 1;
/// Highest version this reader understands. The reader is TOLERANT: it
/// accepts anything in [1, kSonySnapVersionMax] and gates every field added
/// after v1 on `r.has()`, so a bump does not reject older .pom2snap files
/// (the user would see "MEX truncated"). 2: the records a build of 2026-12-02
/// (main 8c6b8892) wrote, the anchor always present.
constexpr uint16_t kSonySnapVersionMax = 2;
}  // namespace

void Sony35Drive::appendSnapshotState(std::vector<uint8_t>& out, bool withAngle) const
{
    byteio::putU32(out, kSonySnapMagic);
    byteio::putU16(out, kSonySnapVersion);
    uint8_t flags = 0;
    if (motorOn_)      flags |= 0x01;
    // Derived from the medium, and ignored on load; it travels so that v1
    // blobs stay byte-compatible in both directions.
    if (isWriteProtected()) flags |= 0x02;
    if (side1_)        flags |= 0x04;
    if (sel_)          flags |= 0x08;
    if (directionIn_)  flags |= 0x10;
    if (dskchg_)       flags |= 0x20;
    // The EJECT latch: a second tail word after the angle's, and only while
    // the latch is up. v1.3.3 ignores the bit and what follows the angle.
    const bool latch = withAngle && ejectAt_ != kNoAnchor;
    if (latch)         flags |= 0x40;
    out.push_back(flags);
    out.push_back(static_cast<uint8_t>(track_ & 0xFF));
    out.push_back(phases_);
    out.push_back(prevPhases_);
    byteio::putU64(out, lastStrobeCycle_);
    // Optional tail: the disk's angle, only while a disk turns or coasts
    // after a disable (monW keeps the anchor; MotorOff drops it, so a stopped
    // disk has none, and its record stays byte for byte what 1.3.0 wrote —
    // which a Liron session's canonical check in 1.3.0 compares). An EMPTY
    // drive's angle is never read (no medium, no transitions; writeFlux
    // returns) and the next medium change drops it (notifyMediaChange), so
    // it is not written either: the firmware's probe of an empty drive
    // strobes MotorOn (a Liron's at every boot scan), and its record has to
    // stay 1.3.0's.
    const bool angle = withAngle && revAnchor_ != kNoAnchor && isInserted();
    if (angle || latch)      // kNoAnchor is out of every reader's bounds: no angle
        byteio::putU64(out, static_cast<uint64_t>(angle ? revAnchor_ : kNoAnchor));
    if (latch) byteio::putU64(out, static_cast<uint64_t>(ejectAt_));
}

bool Sony35Drive::loadSnapshotState(const uint8_t* data, std::size_t len, bool commit)
{
    if (!data) return false;
    byteio::Reader r(data, len);
    if (!r.has(4 + 2 + 4 + 8)) return false;
    if (r.u32() != kSonySnapMagic) return false;
    const uint16_t version = r.u16();
    if (version == 0 || version > kSonySnapVersionMax) return false;
    if (!commit) return true;

    const uint8_t flags = r.u8();
    motorOn_      = (flags & 0x01) != 0;
    // flags & 0x02 (write protect) is ignored: the medium answers.
    side1_        = (flags & 0x04) != 0;
    sel_          = (flags & 0x08) != 0;
    directionIn_  = (flags & 0x10) != 0;
    dskchg_       = (flags & 0x20) != 0;
    // 80 cylinders: a restored 200 would silently make the drive read nothing
    // for the rest of the session.
    const int t = static_cast<int>(r.u8());
    track_       = (t >= 0 && t < 80) ? t : 0;
    phases_      = r.u8();
    prevPhases_  = r.u8();
    lastStrobeCycle_ = r.u64();
    // The optional tail: the disk's angle. A record without it (a stopped
    // disk, or an older build) has none: the IWM's restored attach cycle
    // seeds it at the next read (revolutionAnchor).
    revAnchor_ = kNoAnchor;
    if (r.has(8)) {
        const int64_t a = static_cast<int64_t>(r.u64());
        // Negative is legal: a zone step early in a run re-bases the anchor
        // before cycle 0 (rebaseAnchorForStep). The bound keeps `× ticks`
        // inside 64 bits.
        constexpr int64_t kBound = INT64_MAX / POM2_IWM_TICKS_PER_CPU_CYCLE;
        if (a >= -kBound && a <= kBound) revAnchor_ = a;
    }
    ejectAt_ = kNoAnchor;
    if ((flags & 0x40) && r.has(8)) {
        const int64_t at = static_cast<int64_t>(r.u64());
        if (at >= 0) ejectAt_ = at;
    }
    // A restored machine is not mid-write: the arc that was open when the
    // snapshot was taken died with the controller state around it. Its aim
    // with it — writeAnchorTick_ was the LIVE drive's, latched in a timeline
    // the restore abandons.
    writeVoid_       = false;
    writeActive_     = false;
    writeCursorTick_ = INT64_MIN;
    writeAnchorTick_ = INT64_MIN;
    // The bit-cell cache is keyed on (track, side) and is a pure function of
    // the mounted image, so drop it rather than serialise ~100 KB per frame.
    invalidateCache();
    return true;
}

}  // namespace pom2
