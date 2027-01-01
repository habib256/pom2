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

// Pins the content-driven skew sniff that decides DOS 3.3 vs ProDOS sector
// order from file content, overriding the extension when they disagree.
//
// Three real disks, then a synthetic one:
//   1. cc65-Chess.po — `.po` extension but DOS-3.3-skewed payload. Must
//      detect via the vol-header sniff at the .dsk position (file offset
//      0xB00) and downgrade to Dos33; misclassified, the boot hangs.
//   2. ProDOS_2_4_3.po — `.po` extension with matching ProDOS skew. Must
//      stay ProDOS without override.
//   3. dos33_master.dsk — DOS skew. Must stay Dos33: a real DOS disk may
//      have a $Fx byte at offset 0x404 in its catalog (false positive).
//   4. The name-character validation in `looksLikeVolHeader`: an image whose
//      alternate-skew offset has the right header byte but bogus name
//      characters must NOT trigger an override.
//
// A missing fixture is a HARD failure for the three real disks: treated as a
// skip, a stale probe list would pass silently.

#include "DiskImage.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

bool runRealDiskCase(const char* fixtureName,
                     DiskImage::SectorOrder expected,
                     const char* label)
{
    // ctest cwd is build/tests/. WOZ images are under disks_5.4/woz/, sector
    // images under disks_5.4/dsk/; the disks_5.4/ and disks2/ roots are for
    // older layouts.
    static const char* prefixes[] = {
        "../../disks_5.4/",      "../../disks_5.4/dsk/",  "../../disks_5.4/woz/",
        "../../disks2/",
        "disks_5.4/",            "disks_5.4/dsk/",        "disks_5.4/woz/",
        "disks2/",
    };
    std::string path;
    for (const char* pfx : prefixes) {
        const std::string candidate = std::string(pfx) + fixtureName;
        std::ifstream f(candidate, std::ios::binary);
        if (f) { path = candidate; break; }
    }
    if (path.empty()) {
        std::fprintf(stderr,
            "%s: required fixture %s not found under disks_5.4/, disks_5.4/dsk/, "
            "disks_5.4/woz/, or disks2/ — failing loud rather than silently "
            "green-passing (fix the fixture or extend the probe list)\n",
            label, fixtureName);
        return false;
    }

    DiskImage img;
    if (!img.loadFile(path)) {
        std::fprintf(stderr, "%s: loadFile(%s) failed: %s\n", label,
                     path.c_str(), img.getLastError().c_str());
        return false;
    }
    const auto got = img.getSectorOrder();
    if (got != expected) {
        std::fprintf(stderr,
            "%s: sector order mismatch for %s (got %s, want %s)\n",
            label, path.c_str(),
            got == DiskImage::SectorOrder::ProDOS ? "ProDOS" : "Dos33",
            expected == DiskImage::SectorOrder::ProDOS ? "ProDOS" : "Dos33");
        return false;
    }
    return true;
}

// A 143360-byte file whose alternate-skew vol-header offset LOOKS like a vol
// dir entry (prev=0, next=3, storage_type=$F, name_length=4) but whose 4 name
// bytes are spaces, not valid ProDOS name chars: no override.
bool runSpoofNegativeCase()
{
    std::vector<uint8_t> buf(143360, 0);

    // ProDOS boot block signature (01 38 B0 03 4C) at offset 0, so the file
    // looks superficially like a ProDOS image.
    static const uint8_t kProdosBoot[5] = {0x01, 0x38, 0xB0, 0x03, 0x4C};
    std::memcpy(buf.data(), kProdosBoot, sizeof(kProdosBoot));

    // The PROPER ProDOS position (file offset 0x400) has nothing, so
    // prodosVolHere is false. The ALTERNATE DOS-skew position (0xB00) has a
    // plausible header shape; only the name-char check rejects it.
    buf[0xB00] = 0x00;        // prev_block lo
    buf[0xB01] = 0x00;        // prev_block hi
    buf[0xB02] = 0x03;        // next_block lo
    buf[0xB03] = 0x00;        // next_block hi
    buf[0xB04] = 0xF4;        // storage_type=$F, name_length=4
    buf[0xB05] = 0x20;        // name[0] = ' ' — bogus
    buf[0xB06] = 0x20;
    buf[0xB07] = 0x20;
    buf[0xB08] = 0x20;

    const std::string path = "skew_spoof_synthetic.po";
    std::ofstream wf(path, std::ios::binary | std::ios::trunc);
    if (!wf) {
        std::fprintf(stderr, "spoof: cannot create temp file\n");
        return false;
    }
    wf.write(reinterpret_cast<const char*>(buf.data()),
             static_cast<std::streamsize>(buf.size()));
    wf.close();

    DiskImage img;
    const bool ok = img.loadFile(path);
    std::remove(path.c_str());
    if (!ok) {
        std::fprintf(stderr, "spoof: load failed: %s\n",
                     img.getLastError().c_str());
        return false;
    }
    // No valid ProDOS vol header at either position: the extension's ProDOS
    // default stays.
    if (img.getSectorOrder() != DiskImage::SectorOrder::ProDOS) {
        std::fprintf(stderr,
            "spoof: sniff false-positive — got Dos33, want ProDOS "
            "(name bytes are spaces, not ProDOS chars)\n");
        return false;
    }
    return true;
}

}  // namespace

int main()
{
    bool ok = true;
    ok &= runRealDiskCase("cc65-Chess.po",
                          DiskImage::SectorOrder::Dos33,
                          "cc65-Chess.po");
    ok &= runRealDiskCase("ProDOS_2_4_3.po",
                          DiskImage::SectorOrder::ProDOS,
                          "ProDOS_2_4_3.po");
    ok &= runRealDiskCase("dos33_master.dsk",
                          DiskImage::SectorOrder::Dos33,
                          "dos33_master.dsk");
    ok &= runSpoofNegativeCase();

    if (!ok) return 1;
    std::printf("disk_skew_sniff_smoke OK: 3 real disks + spoof negative\n");
    return 0;
}
