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

// CharRomCatalog — the locale table, its settings keys, and the profile
// partition that decides which entries a machine may be offered.
//
// The 2026-08-28 coverage run put this file at 0 %: it is reachable only
// from three UI translation units, and nothing headless linked it. What it
// holds is not UI, though — it is a *persistence contract* (`state.cfg`
// stores a string key) and a *dispatch table* written three times over:
// once as the catalog vector, once as the enum→key switch, and once as the
// key→enum `if` chain. Three hand-synced copies of one mapping is the exact
// shape that drifts, and the drift is silent: a locale whose key is missing
// from `charRomLocaleFromKey` reads back as ProfileDefault, so the user's
// French //e ROM quietly becomes the stock US one on the next launch, with
// no error anywhere. That is what this file exists to make loud.
//
// The key strings themselves are asserted verbatim. They are on disk in
// every user's settings file; renaming one is not a refactor, it is a
// migration, and the test is where that has to be noticed.

#include "TestTempPath.h"
#include "CharRomCatalog.h"
#include "keyboard/NationalKeys.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool cond, const std::string& what)
{
    if (!cond) { std::printf("FAIL: %s\n", what.c_str()); ++failures; }
}

using pom2::CharRomLocale;
using pom2::SystemProfile;

// Every enum value, listed by hand on purpose: adding a locale must force a
// visit here, and the compiler cannot see an omission from this array the way
// `-Wswitch` sees one in `charRomLocaleKey`.
const std::vector<CharRomLocale> kAllLocales = {
    CharRomLocale::ProfileDefault,
    CharRomLocale::AppleIIClassic,
    CharRomLocale::VidexLowerCase,
    CharRomLocale::AppleIIeUS_Enhanced,
    CharRomLocale::AppleIIeUS_Unenhanced,
    CharRomLocale::AppleIIeFrench,
    CharRomLocale::AppleIIeFrenchCanadian,
    CharRomLocale::AppleIIeFrenchCanadianUnenhanced,
    CharRomLocale::AppleIIeUK_Enhanced,
    CharRomLocale::AppleIIeUK_Unenhanced,
    CharRomLocale::AppleIIeGerman,
    CharRomLocale::AppleIIeGermanImproved,
    CharRomLocale::AppleIIeGermanEnhanced,
    CharRomLocale::AppleIIeFrench8k_FR,
    CharRomLocale::AppleIIeFrench8k_US,
    CharRomLocale::AppleIIeFrenchTouchBlock,
    CharRomLocale::AppleIIeUS_MouseTextIIgs,
    CharRomLocale::AppleIIeReActive,
};

const std::vector<SystemProfile> kAllProfiles = {
    SystemProfile::AppleII,
    SystemProfile::AppleIIPlus,
    SystemProfile::AppleIIeUnenhanced,
    SystemProfile::AppleIIe,
    SystemProfile::AppleIIc,
    SystemProfile::AppleIIcPlus,
    SystemProfile::AppleIIeUnenhancedPAL,
    SystemProfile::AppleIIePAL,
    SystemProfile::AppleIIcPAL,
};

}  // namespace

int main()
{
    const auto& cat = pom2::charRomCatalog();

    // ── The settings round-trip ──────────────────────────────────────────
    // The failure this catches: a locale added to the catalog and to the
    // enum→key switch, but not to the key→enum chain. Everything compiles,
    // the dropdown works for the whole session, and the choice is lost on
    // restart.
    for (CharRomLocale l : kAllLocales) {
        const char* key = pom2::charRomLocaleKey(l);
        expect(key != nullptr && key[0] != '\0',
               "every locale has a non-empty settings key");
        expect(pom2::charRomLocaleFromKey(key) == l,
               std::string("key round-trip for '") + key + "'");
    }

    // Keys are unique — two locales sharing one key makes the round-trip
    // above pass for one of them and silently alias the other.
    {
        std::set<std::string> seen;
        for (CharRomLocale l : kAllLocales) {
            const std::string key = pom2::charRomLocaleKey(l);
            expect(seen.insert(key).second,
                   "settings key '" + key + "' is used by exactly one locale");
        }
    }

    // The keys are on disk in every user's state.cfg. Pinned verbatim so a
    // rename is a decision, not a diff nobody reads.
    {
        const std::vector<std::pair<CharRomLocale, const char*>> kKeys = {
            { CharRomLocale::ProfileDefault,                   "default" },
            { CharRomLocale::AppleIIClassic,                   "ii_classic" },
            { CharRomLocale::VidexLowerCase,                   "videx_lc" },
            { CharRomLocale::AppleIIeUS_Enhanced,              "iie_us" },
            { CharRomLocale::AppleIIeUS_Unenhanced,            "iie_us_unenh" },
            { CharRomLocale::AppleIIeFrench,                   "iie_fr" },
            { CharRomLocale::AppleIIeFrenchCanadian,           "iie_frca" },
            { CharRomLocale::AppleIIeFrenchCanadianUnenhanced, "iie_frca_unenh" },
            { CharRomLocale::AppleIIeUK_Enhanced,              "iie_uk" },
            { CharRomLocale::AppleIIeUK_Unenhanced,            "iie_uk_unenh" },
            { CharRomLocale::AppleIIeGerman,                   "iie_de" },
            { CharRomLocale::AppleIIeGermanImproved,           "iie_de_improved" },
            { CharRomLocale::AppleIIeGermanEnhanced,           "iie_de_enh" },
            { CharRomLocale::AppleIIeFrench8k_FR,              "iie_fr8k_fr" },
            { CharRomLocale::AppleIIeFrench8k_US,              "iie_fr8k_us" },
            { CharRomLocale::AppleIIeFrenchTouchBlock,         "iie_ft_block" },
            { CharRomLocale::AppleIIeUS_MouseTextIIgs,         "iie_us_mt_iigs" },
            { CharRomLocale::AppleIIeReActive,                 "iie_reactive" },
        };
        expect(kKeys.size() == kAllLocales.size(),
               "the pinned key table covers every locale");
        for (const auto& [l, key] : kKeys)
            expect(std::string(pom2::charRomLocaleKey(l)) == key,
                   std::string("key is still '") + key + "'");
    }

    // An unknown key — a settings file written by a future build, or one a
    // user edited — must fall back, not crash or alias.
    expect(pom2::charRomLocaleFromKey("") == CharRomLocale::ProfileDefault,
           "empty key falls back to ProfileDefault");
    expect(pom2::charRomLocaleFromKey("iie_es") == CharRomLocale::ProfileDefault,
           "unknown key falls back to ProfileDefault");

    // ── Catalog completeness and lookup ──────────────────────────────────
    for (CharRomLocale l : kAllLocales) {
        bool found = false;
        for (const auto& e : cat) if (e.locale == l) { found = true; break; }
        expect(found, std::string("locale '") + pom2::charRomLocaleKey(l) +
                      "' has a catalog entry");
        expect(pom2::charRomEntry(l).locale == l,
               std::string("charRomEntry resolves '") +
               pom2::charRomLocaleKey(l) + "'");
    }

    // Defensive path documented in the header: a tag out of range must land
    // on ProfileDefault rather than read past the vector.
    expect(pom2::charRomEntry(static_cast<CharRomLocale>(200)).locale ==
               CharRomLocale::ProfileDefault,
           "an out-of-range tag falls back to ProfileDefault");

    for (const auto& e : cat) {
        expect(e.displayName != nullptr && e.displayName[0] != '\0',
               "every entry has a display name");
        if (e.locale == CharRomLocale::ProfileDefault) {
            expect(std::string(e.path).empty(),
                   "ProfileDefault carries no path");
        } else {
            const std::string p = e.path;
            expect(!p.empty(), "a real locale carries a path");
            expect(p.rfind("roms/", 0) == 0,
                   "catalog path '" + p + "' is stored roms/-relative "
                   "(resolveCharRomPath probes from there)");
        }
    }

    // ── The 8 KB two-set part ────────────────────────────────────────────
    // 342-0274-A holds both charsets in one dump; POM2 offers each bank as
    // its own entry. Both entries pointing at bank 0 would draw identical
    // glyphs in the picker — the failure the header warns about.
    {
        const auto& fr = pom2::charRomEntry(CharRomLocale::AppleIIeFrench8k_FR);
        const auto& us = pom2::charRomEntry(CharRomLocale::AppleIIeFrench8k_US);
        expect(std::string(fr.path) == std::string(us.path),
               "both 342-0274-A entries name the same dump");
        expect(pom2::charRomBank(CharRomLocale::AppleIIeFrench8k_FR) == 0 &&
               pom2::charRomBank(CharRomLocale::AppleIIeFrench8k_US) == 1,
               "the two 342-0274-A entries select different banks");
    }
    // The French Touch "Block ASCII" 8 KB part is DUAL-BANK: it carries a
    // sentinel bank of -1 so Memory::loadCharRom keeps both 4 KB sets and lets
    // annunciator 2 ($C05C/$C05D) pick the live one at render time. (Block
    // ASCII Anthology switches its whole font that way — normal-text intro vs
    // block-glyph art.)
    expect(pom2::charRomBank(CharRomLocale::AppleIIeFrenchTouchBlock) == -1,
           "the Block ASCII 8 KB part is dual-bank (AN2-switchable, bank -1)");
    for (CharRomLocale l : kAllLocales) {
        if (l == CharRomLocale::AppleIIeFrench8k_US) continue;
        if (l == CharRomLocale::AppleIIeFrenchTouchBlock) continue;  // dual-bank
        expect(pom2::charRomBank(l) == 0,
               std::string("2 KB / 4 KB part '") + pom2::charRomLocaleKey(l) +
               "' selects bank 0");
    }
    expect(pom2::charRomBank(static_cast<CharRomLocale>(200)) == 0,
           "an out-of-range tag banks to 0");

    // ── A 1983 //e without its dump: the 1985 set less MouseText ─────────
    {
        namespace fs = std::filesystem;
        const fs::path dir = pom2test::tempDir() / "pom2_char_rom_catalog";
        fs::create_directories(dir);
        const auto put = [&](const char* name, std::size_t size, int seed) {
            std::ofstream f(dir / name, std::ios::binary | std::ios::trunc);
            for (std::size_t i = 0; i < size; ++i) f.put(static_cast<char>(i * 7 + i / 256 + seed));
            f.close();
            return (dir / name).string();
        };
        const std::string enhanced = put("enhanced.rom", 4096, 1), two = put("two.rom", 2048, 2),
                          broken = put("broken.rom", 100, 3), none = (dir / "absent.rom").string();
        auto set = pom2::loadCharRomSet({none, two}, {none, enhanced});
        expect(set.rebuilt && set.path == enhanced && set.bytes.size() == 4096, "rebuilt before a 2 KB set");
        bool same = set.bytes.size() == 4096;
        for (std::size_t i = 0; same && i < 4096; ++i) {
            const std::size_t from = i / 8 >= 0x40 && i / 8 < 0x60 ? i - 0x200 : i;
            same = set.bytes[i] == static_cast<uint8_t>(from * 7 + from / 256 + 1);
        }
        expect(same, "$40-$5F are $00-$1F again, nothing else moved");
        expect(!pom2::loadCharRomSet({enhanced}, {enhanced}).rebuilt, "its own dump wins");
        set = pom2::loadCharRomSet({none, two}, {});
        expect(!set.rebuilt && set.path == two && set.bytes.size() == 2048, "another machine keeps its order");
        expect(pom2::loadCharRomSet({broken, two}, {}).path == two, "a file of a wrong size is passed over");
        set = pom2::loadCharRomSet({none, broken}, {broken});
        expect(set.bytes.empty() && set.path.empty(), "nothing usable says so");
        std::error_code ec;
        fs::remove_all(dir, ec);

        // [C] The two dumps themselves, where both are installed.
        const auto real = pom2::loadCharRomSet({"roms/apple2e_char_2k.rom"}, {});
        const auto made = pom2::loadCharRomSet({}, {"roms/apple2e_char.rom"});
        if (real.bytes.size() == 4096 && made.rebuilt)
            expect(real.bytes == made.bytes, "342-0265-A less MouseText is 342-0133-A, byte for byte");
        else std::printf("note: 342-0133-A or 342-0265-A absent, comparison skipped\n");
    }

    // ── The profile partition ────────────────────────────────────────────
    // A 4 KB IIe ROM on a II+ renders garbage and a 2 KB ROM on a //e kills
    // MouseText, so the dropdown is strictly partitioned. Two properties
    // matter: no profile is ever offered an empty list (the user could not
    // get back to "Default"), and exactly one Default is offered — the
    // catalog holds two, one per family.
    for (SystemProfile p : kAllProfiles) {
        int offered = 0, defaults = 0;
        for (const auto& e : cat)
            if (pom2::charRomFitsProfile(e, p)) {
                ++offered;
                if (e.locale == CharRomLocale::ProfileDefault) ++defaults;
            }
        expect(offered > 1, "a profile is offered more than just a default");
        expect(defaults == 1, "exactly one 'Default (per profile)' per profile");
    }

    // No orphan entries: everything in the catalog is reachable from at
    // least one profile, or it is a row nobody can ever pick.
    for (const auto& e : cat) {
        bool reachable = false;
        for (SystemProfile p : kAllProfiles)
            if (pom2::charRomFitsProfile(e, p)) { reachable = true; break; }
        expect(reachable, std::string("entry '") + e.displayName +
                          "' is offered by some profile");
    }

    // And the partition is the one documented: II / II+ see the two 2 KB
    // parts and no IIe ROM; every IIe-class profile sees the reverse.
    {
        const auto& classic = pom2::charRomEntry(CharRomLocale::AppleIIClassic);
        const auto& videx   = pom2::charRomEntry(CharRomLocale::VidexLowerCase);
        const auto& iieFr   = pom2::charRomEntry(CharRomLocale::AppleIIeFrench);
        for (SystemProfile p : { SystemProfile::AppleII, SystemProfile::AppleIIPlus }) {
            expect(pom2::charRomFitsProfile(classic, p),
                   "II/II+ is offered the classic 2 KB generator");
            expect(pom2::charRomFitsProfile(videx, p),
                   "II/II+ is offered the Videx LOWER CASE CHIP");
            expect(!pom2::charRomFitsProfile(iieFr, p),
                   "II/II+ is NOT offered a 4 KB IIe ROM");
        }
        for (SystemProfile p : { SystemProfile::AppleIIe,
                                 SystemProfile::AppleIIeUnenhanced,
                                 SystemProfile::AppleIIc,
                                 SystemProfile::AppleIIcPlus,
                                 SystemProfile::AppleIIeUnenhancedPAL,
                                 SystemProfile::AppleIIePAL,
                                 SystemProfile::AppleIIcPAL }) {
            expect(pom2::charRomFitsProfile(iieFr, p),
                   "a IIe-class profile is offered the IIe ROMs");
            expect(!pom2::charRomFitsProfile(classic, p),
                   "a IIe-class profile is NOT offered the 2 KB classic part");
            expect(!pom2::charRomFitsProfile(videx, p),
                   "a IIe-class profile is NOT offered the Videx chip");
        }
    }

    // ── Path resolution ──────────────────────────────────────────────────
    // ProfileDefault must resolve to nothing at all: the caller's contract is
    // to fall back to the profile's own probe order, and a non-empty string
    // here would load some arbitrary file instead.
    expect(pom2::resolveCharRomPath(CharRomLocale::ProfileDefault).empty(),
           "ProfileDefault resolves to an empty path");
    expect(pom2::resolveCharRomPath(std::string()).empty(),
           "an empty catalog path resolves to an empty path");
    expect(pom2::resolveCharRomPath(std::string("roms/no_such_char_rom.bin")).empty(),
           "a missing dump resolves to an empty path, not a bogus one");

    // Whatever the probe does return must exist — the caller opens it
    // without checking. Dumps are optional, so a locale that resolves to
    // nothing is not a failure here.
    int resolved = 0;
    for (const auto& e : cat) {
        if (std::string(e.path).empty()) continue;
        const std::string got = pom2::resolveCharRomPath(e.locale);
        if (got.empty()) continue;
        ++resolved;
        expect(std::filesystem::exists(got),
               "resolved path '" + got + "' exists on disk");
        // The ROM Status panel judges a present dump by the size the entry
        // implies (RomStatus_ImGui: `size`, else 4 KB IIe-class / 2 KB).
        // The 8 KB two-set parts used to be painted red as "a different
        // file, not a variant" (bug hunt 2026-09-16).
        std::error_code sec;
        const auto have = std::filesystem::file_size(got, sec);
        const std::size_t want = e.size ? e.size : (e.isIIeClass ? 4096u : 2048u);
        expect(!sec && have == want,
               std::string(e.displayName) + ": the shipped dump is " +
               std::to_string(have) + " bytes, the panel expects " +
               std::to_string(want));
    }
    std::printf("char_rom_catalog: %d/%zu dumps present\n",
                resolved, cat.size());

    // ── The two custom 4 KB sets are what their rows say ─────────────────
    // Both are edits of the stock US Enhanced set (342-0265-A), and the row
    // names promise the edit, so the edit is pinned glyph by glyph (8 bytes
    // per glyph, $000-$1FF). The upper 2 KB are the //e's lo-res dot
    // patterns, not characters, and neither variant touches them. Skipped
    // when a dump is absent (a trimmed roms/).
    {
        auto readAll = [](const std::string& path) {
            std::vector<unsigned char> b;
            if (path.empty()) return b;
            std::FILE* f = std::fopen(path.c_str(), "rb");
            if (!f) return b;
            unsigned char buf[4096];
            std::size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
            std::fclose(f);
            return b;
        };
        auto changedGlyphs = [](const std::vector<unsigned char>& a,
                                const std::vector<unsigned char>& b) {
            std::set<int> g;
            for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
                if (a[i] != b[i]) g.insert(static_cast<int>(i / 8));
            return g;
        };
        const auto stock   = readAll(pom2::resolveCharRomPath(CharRomLocale::AppleIIeUS_Enhanced));
        const auto mtIIgs  = readAll(pom2::resolveCharRomPath(CharRomLocale::AppleIIeUS_MouseTextIIgs));
        const auto reactiv = readAll(pom2::resolveCharRomPath(CharRomLocale::AppleIIeReActive));
        if (stock.size() == 4096 && mtIIgs.size() == 4096) {
            expect(changedGlyphs(stock, mtIIgs) == std::set<int>{0x46, 0x47},
                   "MouseText IIgs differs from 342-0265-A in MouseText $46/$47 only");
            // $46 is the Return symbol: a lit right-hand column on rows 0-5.
            for (int r = 0; r < 6; ++r)
                expect((mtIIgs[0x46 * 8 + r] & 0x40) != 0,
                       "MouseText IIgs $46 is the Return symbol");
        } else {
            std::printf("char_rom_catalog: skip MouseText IIgs glyph check\n");
        }
        if (stock.size() == 4096 && mtIIgs.size() == 4096 && reactiv.size() == 4096) {
            const std::set<int> g = changedGlyphs(stock, reactiv);
            expect(g.count(0x46) && g.count(0x47) &&
                   std::equal(mtIIgs.begin() + 0x46 * 8, mtIIgs.begin() + 0x48 * 8,
                              reactiv.begin() + 0x46 * 8),
                   "ReActive carries the same MouseText $46/$47");
            expect(g.count(0x7F) == 1 && g.count(0xFF) == 1,
                   "ReActive redraws DEL ($7F) — an Apple logo, not the checker");
            expect(!g.empty() && *g.rbegin() < 0x100,
                   "ReActive leaves the lo-res half ($1000-$1FFF) alone");
            expect(g.size() == 51, "ReActive changes 51 glyphs, got " +
                                   std::to_string(g.size()));
        } else {
            std::printf("char_rom_catalog: skip ReActive glyph check\n");
        }
    }

    // ── The Enhanced German set, 342-0275-A, built from two dumps ────────
    {
        const auto& entry = pom2::charRomEntry(CharRomLocale::AppleIIeGermanEnhanced);
        const auto de = pom2::loadCatalogCharRom(entry);
        const auto us = pom2::loadCatalogCharRom(pom2::charRomEntry(CharRomLocale::AppleIIeUS_Enhanced));
        if (de.bytes.size() == 4096 && us.bytes.size() == 4096) {
            expect(pom2::charRomPresent(entry) && de.rebuilt && !us.rebuilt, "German set completed, US set as read");
            uint32_t crc = 0xFFFFFFFFu;
            for (const auto* half : { &de.bytes, &us.bytes })
                for (uint8_t b : *half) {
                    crc ^= b;
                    for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
                }
            expect(~crc == 0xdac59882u, "German set + US set = Apple's 342-0275-A");
        } else {
            std::printf("char_rom_catalog: skip the Enhanced German set\n");
        }
        std::vector<uint8_t> small(2048), whole(4096, 1), donor(4096, 2);
        expect(!pom2::addMouseText(small, donor) && !pom2::addMouseText(whole, small), "4 KB sets only");
        expect(pom2::addMouseText(whole, donor) && std::count(whole.begin(), whole.end(), 2) == 256 &&
               whole[0x200] == 2 && whole[0x2FF] == 2, "codes $40-$5F alone");
    }

    // ── National keyboards ───────────────────────────────────────────────
    // [B] Apple IIc Technical Reference, 2nd ed., Table E-9 p. 494, E-2 to E-5
    // pp. 483-488; Apple //e Manuel de référence (1982), Table 2-3 pp. 15-16.
    {
        using namespace pom2::nationalkeys;
        const auto iie = SystemProfile::AppleIIePAL;
        expect(setFor(CharRomLocale::AppleIIeFrench8k_FR, iie) == Set::French &&
               setFor(CharRomLocale::AppleIIeFrench, SystemProfile::AppleIIcPAL) == Set::French &&
               setFor(CharRomLocale::AppleIIeFrenchCanadian, iie) == Set::Canadian &&
               setFor(CharRomLocale::AppleIIeGerman, iie) == Set::German &&
               setFor(CharRomLocale::AppleIIeGermanEnhanced, iie) == Set::German &&
               setFor(CharRomLocale::AppleIIeUK_Enhanced, iie) == Set::British,
               "the character set names the keyboard");
        expect(setFor(CharRomLocale::AppleIIeFrench8k_US, iie) == Set::None &&
               setFor(CharRomLocale::ProfileDefault, iie) == Set::None &&
               setFor(CharRomLocale::AppleIIeUS_Enhanced, iie) == Set::None &&
               setFor(CharRomLocale::AppleIIeFrench, SystemProfile::AppleIIPlus) == Set::None,
               "an American set, or a ][+, has no national key");
        const struct { Set s; uint32_t c; int code; } kE9[] = {
            {Set::French, 0xA3, 0x23}, {Set::French, 0xE0, 0x40}, {Set::French, 0xB0, 0x5B},
            {Set::French, 0xE7, 0x5C}, {Set::French, 0xA7, 0x5D}, {Set::French, 0xE9, 0x7B},
            {Set::French, 0xF9, 0x7C}, {Set::French, 0xE8, 0x7D}, {Set::French, 0xA8, 0x7E},
            {Set::German, 0xA7, 0x40}, {Set::German, 0xC4, 0x5B}, {Set::German, 0xD6, 0x5C},
            {Set::German, 0xDC, 0x5D}, {Set::German, 0xE4, 0x7B}, {Set::German, 0xF6, 0x7C},
            {Set::German, 0xFC, 0x7D}, {Set::German, 0xDF, 0x7E}, {Set::British, 0xA3, 0x23},
            {Set::German, 0xA3, -1},   {Set::German, 0xE9, -1},   {Set::British, 0xE9, -1},
            {Set::French, 0xC9, -1},   {Set::French, 0xDF, -1} };
        for (const auto& k : kE9) {
            expect(code(k.s, k.c) == k.code, "Table E-9, character " + std::to_string(k.c));
            if (k.s == Set::French) expect(code(Set::Canadian, k.c) == k.code, "Table E-4, the same codes");
            expect(typed(Set::None, k.c).empty(), "nothing with an American set");
        }
        expect(typed(Set::French, 0xE9) == "\x7B" && typed(Set::French, 0xEA) == "^e" &&
               typed(Set::Canadian, 0xEF) == "~i" && typed(Set::German, 0xEA) == "^e",
               "no dead key: a composed letter is its two strokes");
        expect(typed(Set::German, 0xEB).empty() && typed(Set::German, 0xE4) == "\x7B" &&
               typed(Set::British, 0xEA).empty() && typed(Set::French, 0x20AC).empty(),
               "no stroke for a character the keyboard cannot make");
        const std::string text = "\xC3\xA9t\xC3\xA9 \xC2\xA3 \xC3\xAA\r";      // été £ ê
        expect(pasteText(Set::French, text) == "\x7Bt\x7B # \xC3\xAA\r" &&
               pasteText(Set::None, text) == text, "a paste keeps the national characters");
    }

    if (failures == 0) std::printf("char_rom_catalog: OK\n");
    return failures == 0 ? 0 : 1;
}
