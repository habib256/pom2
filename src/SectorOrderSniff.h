// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// SectorOrderSniff — is a 143 360-byte image in ProDOS or DOS 3.3 sector
// order? Its extension is a hint; its contents decide when they can. One copy
// for everything that reads such a file: a drive (DiskImage) and the ADTPro
// server, which took the name's word and sent a ProDOS disk called .dsk with
// its sectors permuted (bug hunt 2026-12-12).

#ifndef POM2_SECTOR_ORDER_SNIFF_H
#define POM2_SECTOR_ORDER_SNIFF_H

#include <cstddef>
#include <cstdint>

namespace pom2 {

/// [D] CiderPress2 DiskArc/Disk/Unadorned-notes.md @ 3e39aabbca: a ".dsk" "could be
/// block- or sector-order".
/// `base`, `n`: the sectors (n = 143 360). `byName`: what the extension says,
/// kept where the contents do not answer.
inline bool sectorOrderIsProdos(const uint8_t* base, std::size_t n, bool byName)
{
    // A ProDOS volume directory key block lives at file offset 0x400 in a
    // ProDOS-skewed image. Its mirror in a DOS-skewed image (which holds the
    // same ProDOS data via DOS sector order) lands at 0xB00. One without the
    // other is the truth.
    const auto looksLikeVolHeader = [base, n](std::size_t off) -> bool {
        if (off + 20 > n) return false;
        const uint8_t* p = base + off;
        if (p[0] != 0x00 || p[1] != 0x00) return false;
        const unsigned next = static_cast<unsigned>(p[2]) | (static_cast<unsigned>(p[3]) << 8);
        if (next == 0 || next >= 280) return false;  // 280-block vol = blocks 0..279
        if ((p[4] & 0xF0) != 0xF0) return false;
        const uint8_t nlen = p[4] & 0x0F;
        if (nlen < 1) return false;
        for (uint8_t i = 0; i < nlen; ++i) {
            const uint8_t c = p[5 + i];
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.')) return false;
        }
        return true;
    };
    const bool prodosVol = looksLikeVolHeader(0x400), dosVol = looksLikeVolHeader(0xB00);
    if (prodosVol != dosVol) return prodosVol;
    if (prodosVol) return byName;

    // A DOS 3.3 disk: the vol-dir sniff says nothing about one, so a DOS 3.3
    // master named `.po` was read ProDOS-skewed and booted to a blank screen.
    // The VTOC cannot tell the orders apart — it is track 17 sector 0, and
    // sectors 0 and 15 are fixed points of the skew — but the catalog CHAIN
    // can: sector 15 links to sector 14, which lives at $11E00 in a DOS-order
    // file and at $11100 (ProDOS index 1) in a ProDOS-order one. Only a valid
    // VTOC arms this, so a ProDOS volume never trips it.
    constexpr std::size_t track17 = 17u * 4096u;
    if (track17 + 4096u > n) return byName;
    const uint8_t* v = base + track17;
    if (!(v[1] == 0x11 && v[2] >= 1 && v[2] <= 15 && v[3] == 3 && v[0x34] == 35 && v[0x35] == 16 &&
          v[0x36] == 0x00 && v[0x37] == 0x01))
        return byName;
    const auto catalogSector14 = [v](std::size_t off) {
        return v[off] == 0x00 && v[off + 1] == 0x11 && v[off + 2] == 0x0D;   // next = T17 S13
    };
    const bool dos = catalogSector14(14u * 256u), prodos = catalogSector14(1u * 256u);
    return dos != prodos ? prodos : byName;
}

} // namespace pom2

#endif // POM2_SECTOR_ORDER_SNIFF_H
