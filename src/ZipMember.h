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

// ZipMember.h — read one member out of a zip archive held in memory.
//
// RomFetch unpacks MAME romsets. It used to shell out to `unzip`, falling
// back to `tar` — but GNU tar, the one a Linux box without unzip has, does
// not read zip at all, so the fallback failed every romset there (bug hunt
// 2026-09-16). Stored and deflated members cover every zip RetroBIOS
// serves; the inflater is stb_image's, which POM2 already bundles.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {

/// Extract `member` (its exact name in the archive) from `zip` into `out`.
/// Returns false with `err` set when the member is absent, encrypted, uses a
/// method other than stored/deflate, claims more than `maxBytes`, or fails
/// its CRC-32. `unsupported` is set in the method/encryption case only, so
/// a caller can hand that archive to a host tool instead.
bool readZipMember(const std::vector<std::uint8_t>& zip,
                   const std::string& member,
                   std::vector<std::uint8_t>& out,
                   std::string& err,
                   std::size_t maxBytes,
                   bool* unsupported = nullptr);

/// One central-directory entry: its name and where its record starts, and
/// what that record declares (the sizes a caller can cap BEFORE unpacking).
struct ZipEntry {
    std::string name;
    std::size_t centralOffset = 0;
    std::uint64_t localOffset = 0;
    std::uint32_t compressedSize = 0;
    std::uint32_t uncompressedSize = 0;
};

/// Every entry in `zip`'s central directory, in archive order. Read many
/// members through these: `readZipMember` walks the directory from the start
/// each time, so a loop over 65 535 names did it 65 535 times (bug hunt
/// 2026-11-17: a hostile zip dropped as a ROM froze the UI for a minute).
/// Refused as malformed when two entries share, or overlap, their local
/// header and data: a 3 KB zip whose thousands of entries all named one
/// compressed block unpacked 40 MB (bug hunt 2026-12-01).
bool listZipEntries(const std::vector<std::uint8_t>& zip,
                    std::vector<ZipEntry>& entries, std::string& err);

/// `readZipMember` for an entry `listZipEntries` returned.
bool readZipEntry(const std::vector<std::uint8_t>& zip, const ZipEntry& entry,
                  std::vector<std::uint8_t>& out, std::string& err,
                  std::size_t maxBytes, bool* unsupported = nullptr);

/// Every member name in `zip`'s central directory, in archive order
/// (directories included — they end in '/'). False with `err` set when the
/// archive is malformed.
bool listZipMembers(const std::vector<std::uint8_t>& zip,
                    std::vector<std::string>& names,
                    std::string& err);

/// A gzip file (RFC 1952): its members' contents one after the other, deflate,
/// the optional FEXTRA / FNAME / FCOMMENT fields parsed and FHCRC verified
/// when present; zero bytes after the last member are padding. False with
/// `err` set on a bad header, more than `maxBytes` in all, a failed inflate,
/// a size or CRC-32 mismatch, or other bytes after the end. `name` gets the
/// first member's file name (FNAME) when it carries one.
bool gunzip(const std::vector<std::uint8_t>& gz, std::vector<std::uint8_t>& out,
            std::string& err, std::size_t maxBytes, std::string* name = nullptr);

}  // namespace pom2
