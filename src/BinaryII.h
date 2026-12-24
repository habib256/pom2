// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// BinaryII — reading a Binary II file (.bny, .bqy, .bxy's wrapper): Gary B.
// Little's wrapper that carried ProDOS files and their attributes through a
// modem, one 128-byte header per file, the data padded to 128 bytes, the
// files one after another. POM2 reads it to list and preview what it holds;
// it never writes one.
//
// [B] Apple II File Type Note $E0/$8000, "Binary II File" (Matt Deatherage,
//     July 1989; read in the HTML conversion archived at web.archive.org/web/
//     2016/http://www.1000bit.it/support/manuali/apple/technotes/ftyp/
//     ftn.e0.8000.html on 2026-12-18; a live second copy,
//     nulib.com/library/FTN.e08000.htm, read 2026-12-23, gives the same
//     offsets): ID bytes $0A $47 $4C at +0 and $02
//     at +18; access +3, file type +4, aux type +5 (word), storage type +7;
//     EOF +20 (3 bytes, low first); file name or partial pathname +23
//     (Pascal string, at most 64); GS/OS high bytes +109 (aux), +116 (EOF);
//     phantom flag +124 ("ignore it" when non-zero); data flags +125 (bit 7
//     compressed, bit 6 encrypted, bit 0 sparse, "warn the user that the file
//     must be expanded, decrypted or unpacked"); version +126; files to
//     follow +127. A directory header precedes the files of a partial
//     pathname, "end of file position bytes set to zero, and no data blocks".
// [D] CiderPress II DiskArc/Arc/Binary2-notes.md @ 3134148d: BLU treats a
//     name ending ".QQ" as compressed even without the flag, and writes a
//     directory's EOF copied from its directory entry — so a directory
//     ($0F or storage $0D) is taken here to carry no data whatever its EOF.
// A squeezed file (Squeeze.h) is expanded when its data starts with the
// squeeze magic; otherwise it is listed with its stored bytes. So is a sparse
// one: the note does not give its packing, and no such file was found [F].

#ifndef POM2_BINARY_II_H
#define POM2_BINARY_II_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2::binary2 {

constexpr std::size_t kBlock = 128;

struct Entry {
    std::string path;           ///< ProDOS name or partial pathname, '/'-separated
    uint8_t  access = 0;
    uint8_t  fileType = 0;
    uint32_t auxType = 0;       ///< 16 bits, plus the GS/OS high word
    uint8_t  storageType = 0;
    uint8_t  osType = 0;        ///< +121: 0 ProDOS, 1 DOS 3.3, ...
    bool isDirectory = false;
    bool squeezed = false;      ///< expanded from SQ; `storedName` is what the squeezer kept
    bool encrypted = false;     ///< listed only: the data is not readable
    bool compressedUnknown = false; ///< flagged compressed, not in a form POM2 reads
    bool sparse = false;        ///< flagged sparse: the data is what the header calls packed
    bool checksumDiffers = false;   ///< squeezed, and the expanded sum is not the stored one
    std::string storedName;
    std::vector<uint8_t> data;
};

/// The four ID bytes of a first header.
bool looksLikeBinaryII(const uint8_t* bytes, std::size_t size);

/// Every entry, phantom files left out. False with the reason on a damaged or
/// truncated archive. `maxBytes` bounds the data kept in all.
bool readArchive(const std::vector<uint8_t>& bytes, std::vector<Entry>& out, std::string& error,
                 std::size_t maxBytes = std::size_t{64} << 20);

} // namespace pom2::binary2

#endif // POM2_BINARY_II_H
