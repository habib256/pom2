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

// AyTuneLoader — see the header.

#include "aykeys/AyTuneLoader.h"

#include "aykeys/AyRegisterStream.h"
#include "aykeys/ElectricDuet.h"
#include "aykeys/LhaArchive.h"
#include "aykeys/Mb1Player.h"
#include "aykeys/Pt3Player.h"

#include <cctype>
#include <cstring>

namespace aykeys {

namespace {

bool hasPrefix(const uint8_t* d, std::size_t n, const char* sig)
{
    const std::size_t len = std::strlen(sig);
    return n >= len && std::memcmp(d, sig, len) == 0;
}

}  // namespace

TuneFormat detectTune(const uint8_t* d, std::size_t n)
{
    if (!d || n < 4) return TuneFormat::Unknown;
    // [B] RFC 1952 § 2.3.1: ID1 = 31, ID2 = 139.
    if (d[0] == 0x1F && d[1] == 0x8B) return TuneFormat::Gzip;
    // An LHA header (levels 0-2 all put the method "-l??-" at offset 2).
    // [B] ST-Sound Ymload.cpp depackFile tests "-lh5-" at the same place.
    if (lha::looksLikeArchive(d, n)) return TuneFormat::Lha;
    if (hasPrefix(d, n, "Vgm ")) return TuneFormat::Vgm;
    if (n >= 4 && d[0] == 'Y' && d[1] == 'M') return TuneFormat::Ym;
    if (hasPrefix(d, n, "MIX1")) return TuneFormat::Ym;          // refused by readYm, by name
    if (hasPrefix(d, n, "ProTracker 3.") || hasPrefix(d, n, "Vortex Tracker II") || pt3HeaderTextAt(d, n))
        return TuneFormat::Pt3;
    if (looksLikeMb1(d, n)) return TuneFormat::Mb1;
    return TuneFormat::Unknown;
}

bool isTuneFileName(const std::string& name)
{
    if (isElectricDuetName(name)) return true;
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = name.substr(dot + 1);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == "pt3" || ext == "vgm" || ext == "vgz" || ext == "ym" || ext == "mb";
}

bool loadTune(const std::vector<uint8_t>& bytes, AyTimeline& out, std::string& error,
              const Gunzip& gunzip, const std::string& name)
{
    const uint8_t* d = bytes.data();
    const std::size_t n = bytes.size();
    switch (detectTune(d, n)) {
    case TuneFormat::Gzip: {
        if (!gunzip) { error = "gzip-compressed (.vgz): this build cannot inflate it here"; return false; }
        std::vector<uint8_t> inflated;
        if (!gunzip(bytes, inflated)) { error = "gzip-compressed, and it does not inflate"; return false; }
        if (detectTune(inflated.data(), inflated.size()) == TuneFormat::Gzip) {
            error = "gzip inside gzip: refused";
            return false;
        }
        return loadTune(inflated, out, error, gunzip);
    }
    case TuneFormat::Lha: {
        std::vector<uint8_t> unpacked;
        lha::Member member;
        if (!lha::unpack(d, n, unpacked, member, error)) return false;
        const TuneFormat inner = detectTune(unpacked.data(), unpacked.size());
        if (inner == TuneFormat::Lha || inner == TuneFormat::Gzip) {
            error = "an archive inside an LHA archive: refused";
            return false;
        }
        if (!loadTune(unpacked, out, error, gunzip)) return false;
        // "-lh5-" -> "lh5": said where the window says where the clock came from.
        const std::string method = member.method.size() == 5 ? member.method.substr(1, 3) : member.method;
        out.clockOrigin += ", LHA-packed (" + method + ")";
        return true;
    }
    case TuneFormat::Vgm: return readVgm(d, n, out, error);
    case TuneFormat::Ym:  return readYm(d, n, out, error);
    case TuneFormat::Pt3: return renderPt3(d, n, out, error);
    case TuneFormat::Mb1: return renderMb1(d, n, out, error);
    case TuneFormat::Unknown:
    default:
        if (isElectricDuetName(name)) return renderElectricDuet(d, n, out, error);
        error = "not a PT3, VGM, YM, MB1 or Electric Duet file";
        return false;
    }
}

}  // namespace aykeys
