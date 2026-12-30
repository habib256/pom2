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

#include "CharRomCatalog.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

namespace pom2 {

namespace {

const std::vector<CharRomEntry>& catalogStorage()
{
    // Order matters: the dropdown renders in this order so locales of
    // related origin (FR / FR-CA, UK enh / unenh, DE / DE improved)
    // group together visually.
    static const std::vector<CharRomEntry> all = {
        { CharRomLocale::ProfileDefault,
          "Default (per profile)",                 "",                                  /*isIIeClass=*/true },
        { CharRomLocale::ProfileDefault,
          "Default (per profile)",                 "",                                  /*isIIeClass=*/false },
        // The two ProfileDefault entries are functionally identical but
        // we duplicate them so the dropdown always offers at least one
        // entry for any profile — see charRomFitsProfile. They share a
        // tag so the persistence round-trip stays simple.

        // ── II / II+ (2 KB, uppercase only) ───────────────────────────
        { CharRomLocale::AppleIIClassic,
          "Apple ][/][+ — Classic (US, 2 KB)",     "roms/apple2_char.rom",              false },
        { CharRomLocale::VidexLowerCase,
          "Apple ][/][+ — Videx LOWER CASE CHIP",  "roms/Videx Lower Case Chip ROM.bin", false },

        // ── IIe-class (4 KB, with lowercase + mousetext when Enhanced)
        { CharRomLocale::AppleIIeUS_Enhanced,
          "//e/c — US Enhanced (342-0265-A)",      "roms/apple2e_char_us.rom",          true },
        { CharRomLocale::AppleIIeUS_Unenhanced,
          "//e — US Unenhanced (342-0133-A)",      "roms/apple2e_char_us_unenh.rom",    true },
        // [C] Not 342-0274-A (read off the dumps 2026-12-05): this file is
        // byte-identical to apple2e_char_frca_unenh.rom (341-0168-A) and
        // differs from 342-0274-a.e9 bank 0 only at glyphs $40-$5F, where it
        // has the inverse capitals instead of MouseText — an unenhanced part.
        // The locale key ("iie_fr") is what settings store: the label may move.
        { CharRomLocale::AppleIIeFrench,
          "//e — French Unenhanced (no MouseText)", "roms/apple2e_char_fr.rom",         true },
        { CharRomLocale::AppleIIeFrenchCanadian,
          "//e/c — French Canadian Enhanced",      "roms/apple2e_char_frca.rom",        true },
        { CharRomLocale::AppleIIeFrenchCanadianUnenhanced,
          "//e — French Canadian (341-0168-A)",    "roms/apple2e_char_frca_unenh.rom",  true },
        { CharRomLocale::AppleIIeUK_Enhanced,
          "//e/c — UK Enhanced (342-0273-A)",      "roms/apple2e_char_uk.rom",          true },
        { CharRomLocale::AppleIIeUK_Unenhanced,
          "//e — UK Unenhanced (341-0160-A)",      "roms/apple2e_char_uk_unenh.rom",    true },
        // [D] MAME apple2e.cpp @ 4033598f: this set + the 1983 US one is
        // 341-0161-A (CRC32 0862a145). Apple's Enhanced German part, 342-0275-A
        // (dac59882), is this set with MouseText at $40-$5F, and is built so
        // (addMouseText); the "Improved" file is not it: its ä ö ü ß are redrawn, by whom is unknown [F].
        { CharRomLocale::AppleIIeGerman,
          "//e — German (341-0161-A)",             "roms/apple2e_char_de.rom",          true },
        { CharRomLocale::AppleIIeGermanEnhanced,
          "//e/c — German Enhanced (342-0275-A)",  "roms/apple2e_char_de.rom",          true, 0, 0, true },
        { CharRomLocale::AppleIIeGermanImproved,
          "//e/c — German with MouseText (not Apple's)", "roms/apple2e_char_de_improved.rom", true },

        // The genuine 342-0274-A: one 8 KB part holding BOTH sets, as fitted
        // to the French //e (MAME `apple2eefr` gfx1). Offered as two entries
        // because POM2 selects a bank at load time instead of modelling the
        // machine's charset switch. Note the older "French" entry above is
        // a 4 KB dump that is byte-identical to the FR-CA unenhanced one and
        // is NOT the 342-0274-A part: it is that part's FR bank with the
        // MouseText replaced by uppercase — the FR bank of the UNENHANCED
        // French //e ROM, which MAME numbers 341-0163-A (`apple2efr`, CRC
        // 1824d614 for the whole 8 KB, marked BAD_DUMP because it was
        // rebuilt from 342-0274-A rather than read off a chip).
        // ReActiveMicro sells that same unenhanced part under the
        // 342-0274-A number; MAME's `apple2eefr` gives it to the ENHANCED
        // part these two rows load. The two 8 KB dumps differ in exactly
        // the 32 MouseText glyphs ($40-$5F) of each bank.
        { CharRomLocale::AppleIIeFrench8k_FR,
          "//e — French 342-0274-A (FR bank)",     "roms/342-0274-a.e9",                true, 0, 8192 },
        { CharRomLocale::AppleIIeFrench8k_US,
          "//e — French 342-0274-A (US bank)",     "roms/342-0274-a.e9",                true, 1, 8192 },
        { CharRomLocale::AppleIIeFrenchTouchBlock,
          "//e — French Touch (Block ASCII custom)", "roms/apple2e_char_ft_blockascii.rom", true, -1, 8192 },
        { CharRomLocale::AppleIIeUS_MouseTextIIgs,
          "//e/c — US Enhanced (MouseText IIgs)",  "roms/apple2e_char_us_mt_iigs.rom",  true },
        { CharRomLocale::AppleIIeReActive,
          "//e/c — ReActive (custom)",             "roms/apple2e_char_reactive.rom",    true },
    };
    return all;
}

}  // namespace

const std::vector<CharRomEntry>& charRomCatalog()
{
    return catalogStorage();
}

bool charRomFitsProfile(const CharRomEntry& e, SystemProfile p)
{
    // The profile drives the char ROM layout: II / II+ load a 2 KB file
    // (Memory::loadCharRom accepts either size, but IIe paging on a 2 KB
    // ROM gives no mousetext — and vice-versa the IIe 4 KB ROMs render
    // garbage on a II+ because the upper 2 KB are unused). So we strictly
    // partition the dropdown by profile family.
    const bool iieProfile =
        (p == SystemProfile::AppleIIe              ||
         p == SystemProfile::AppleIIeUnenhanced    ||
         p == SystemProfile::AppleIIc              ||
         p == SystemProfile::AppleIIcPlus          ||
         p == SystemProfile::AppleIIePAL           ||
         p == SystemProfile::AppleIIeUnenhancedPAL ||
         p == SystemProfile::AppleIIcPAL);

    if (e.locale == CharRomLocale::ProfileDefault) {
        // Show exactly one "Default" entry, whichever side matches.
        return e.isIIeClass == iieProfile;
    }
    return e.isIIeClass == iieProfile;
}

const CharRomEntry& charRomEntry(CharRomLocale l)
{
    for (const auto& e : catalogStorage()) {
        if (e.locale == l) return e;
    }
    // Defensive: stale enum value → first ProfileDefault entry.
    return catalogStorage().front();
}

const char* charRomLocaleKey(CharRomLocale l)
{
    switch (l) {
        case CharRomLocale::ProfileDefault:                      return "default";
        case CharRomLocale::AppleIIClassic:                      return "ii_classic";
        case CharRomLocale::VidexLowerCase:                      return "videx_lc";
        case CharRomLocale::AppleIIeUS_Enhanced:                 return "iie_us";
        case CharRomLocale::AppleIIeUS_Unenhanced:               return "iie_us_unenh";
        case CharRomLocale::AppleIIeFrench:                      return "iie_fr";
        case CharRomLocale::AppleIIeFrenchCanadian:              return "iie_frca";
        case CharRomLocale::AppleIIeFrenchCanadianUnenhanced:    return "iie_frca_unenh";
        case CharRomLocale::AppleIIeUK_Enhanced:                 return "iie_uk";
        case CharRomLocale::AppleIIeUK_Unenhanced:               return "iie_uk_unenh";
        case CharRomLocale::AppleIIeGerman:                      return "iie_de";
        case CharRomLocale::AppleIIeGermanImproved:              return "iie_de_improved";
        case CharRomLocale::AppleIIeGermanEnhanced:              return "iie_de_enh";
        case CharRomLocale::AppleIIeFrench8k_FR:                 return "iie_fr8k_fr";
        case CharRomLocale::AppleIIeFrench8k_US:                 return "iie_fr8k_us";
        case CharRomLocale::AppleIIeFrenchTouchBlock:            return "iie_ft_block";
        case CharRomLocale::AppleIIeUS_MouseTextIIgs:            return "iie_us_mt_iigs";
        case CharRomLocale::AppleIIeReActive:                    return "iie_reactive";
    }
    return "default";
}

int charRomBank(CharRomLocale l)
{
    for (const auto& e : charRomCatalog())
        if (e.locale == l) return e.bank;
    return 0;
}

std::string resolveCharRomPath(const std::string& catalogPath)
{
    if (catalogPath.empty()) return {};
    // The catalog stores paths as `roms/foo.rom`. findResource probes the
    // CWD, the build/-relative `../` `../../` roots (dev), and the
    // executable-relative / FHS-install roots (portable bundle, AppImage,
    // /usr/bin) — so the catalog resolves identically on the MainWindow
    // restore path and the live toolbar swap. See ResourcePaths.h.
    return findResource(catalogPath);
}

std::string resolveCharRomPath(CharRomLocale l)
{
    if (l == CharRomLocale::ProfileDefault) return {};
    return resolveCharRomPath(std::string(charRomEntry(l).path));
}

CharRomLocale charRomLocaleFromKey(const std::string& key)
{
    if (key == "ii_classic")        return CharRomLocale::AppleIIClassic;
    if (key == "videx_lc")          return CharRomLocale::VidexLowerCase;
    if (key == "iie_us")            return CharRomLocale::AppleIIeUS_Enhanced;
    if (key == "iie_us_unenh")      return CharRomLocale::AppleIIeUS_Unenhanced;
    if (key == "iie_fr")            return CharRomLocale::AppleIIeFrench;
    if (key == "iie_frca")          return CharRomLocale::AppleIIeFrenchCanadian;
    if (key == "iie_frca_unenh")    return CharRomLocale::AppleIIeFrenchCanadianUnenhanced;
    if (key == "iie_uk")            return CharRomLocale::AppleIIeUK_Enhanced;
    if (key == "iie_uk_unenh")      return CharRomLocale::AppleIIeUK_Unenhanced;
    if (key == "iie_de")            return CharRomLocale::AppleIIeGerman;
    if (key == "iie_de_improved")   return CharRomLocale::AppleIIeGermanImproved;
    if (key == "iie_de_enh")        return CharRomLocale::AppleIIeGermanEnhanced;
    if (key == "iie_fr8k_fr")       return CharRomLocale::AppleIIeFrench8k_FR;
    if (key == "iie_fr8k_us")       return CharRomLocale::AppleIIeFrench8k_US;
    if (key == "iie_ft_block")      return CharRomLocale::AppleIIeFrenchTouchBlock;
    if (key == "iie_us_mt_iigs")    return CharRomLocale::AppleIIeUS_MouseTextIIgs;
    if (key == "iie_reactive")      return CharRomLocale::AppleIIeReActive;
    return CharRomLocale::ProfileDefault;
}

bool removeMouseText(std::vector<uint8_t>& rom)
{
    if (rom.size() != 4096) return false;
    std::copy_n(rom.begin(), 0x20 * 8, rom.begin() + 0x40 * 8);
    return true;
}

bool addMouseText(std::vector<uint8_t>& rom, const std::vector<uint8_t>& enhanced)
{
    if (rom.size() != 4096 || enhanced.size() != 4096) return false;
    std::copy_n(enhanced.begin() + 0x40 * 8, 0x20 * 8, rom.begin() + 0x40 * 8);
    return true;
}

namespace {
// The US Enhanced set, under its two names.
const char* const kEnhancedUs[] = { "roms/apple2e_char_us.rom", "roms/apple2e_char.rom" };

ProfileCharRom read(const std::string& candidate)
{
    ProfileCharRom r;
    r.path = resolveCharRomPath(candidate);
    if (r.path.empty()) return r;
    std::ifstream f(fsPath(r.path), std::ios::binary);
    std::vector<uint8_t> bytes(8193);
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(f.gcount()));
    if (bytes.size() == 2048 || bytes.size() == 4096 || bytes.size() == 8192) r.bytes = std::move(bytes);
    return r;
}
}  // namespace

bool charRomPresent(const CharRomEntry& e)
{
    const std::string own = resolveCharRomPath(std::string(e.path));
    if (own.empty()) return false;
    const auto is4K = [](const std::string& path) {      // what addMouseText() takes
        std::error_code ec;
        return !path.empty() && std::filesystem::file_size(fsPath(path), ec) == 4096 && !ec;
    };
    return !e.addMouseText || (is4K(own) && std::any_of(std::begin(kEnhancedUs), std::end(kEnhancedUs),
        [&](const char* p) { return is4K(resolveCharRomPath(std::string(p))); }));
}

ProfileCharRom loadCatalogCharRom(const CharRomEntry& e)
{
    ProfileCharRom r = read(e.path);
    if (r.bytes.empty() || !e.addMouseText) return r;
    for (const char* donor : kEnhancedUs)
        if (addMouseText(r.bytes, read(donor).bytes)) { r.rebuilt = true; return r; }
    r.bytes.clear();
    return r;
}

ProfileCharRom loadCharRomSet(const std::vector<std::string>& order,
                              const std::vector<std::string>& enhanced)
{
    ProfileCharRom best;
    for (const auto& candidate : order) {
        best = read(candidate);
        if (!best.bytes.empty()) break;
    }
    if (best.bytes.size() < 4096)
        for (const auto& candidate : enhanced) {
            ProfileCharRom r = read(candidate);
            if (!removeMouseText(r.bytes)) continue;
            r.rebuilt = true;
            return r;
        }
    if (best.bytes.empty()) best.path.clear();
    return best;
}

ProfileCharRom loadProfileCharRom(SystemProfile p)
{
    // The 1983 //e is the //e with an NMOS 6502.
    const ProfileConfig& cfg = profileConfig(p);
    const bool of1983 = cfg.iieMode && cfg.defaultCpu == M6502::CpuMode::NMOS;
    return loadCharRomSet(cfg.charRomProbeOrder,
                          of1983 ? std::vector<std::string>{"roms/apple2e_char.rom", "roms/apple2e_char_us.rom"}
                                 : std::vector<std::string>{});
}

}  // namespace pom2
