// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// NationalKeys — the codes a French, Canadian, German or British //e or //c
// keyboard sends for the characters that are not ASCII. Pure tables: the host
// side is MainWindow_Input.cpp (typing) and MainWindow_FileInput.cpp (paste).
//
// One switch turned the keyboard ROM and the character ROM together, so the
// character set the user chose names the keyboard. An American set, and any
// ][ / ][+, has none of these keys.
// See docs/dev/display-char-roms.md § Character generators, the Videx LOWER CASE CHIP, national keys.
//
// [B] Apple IIc Technical Reference, 2nd ed. (page images): Table E-2 p. 483
//     (British), E-3 pp. 484-485 (French), E-4 p. 486 (Canadian), E-5
//     pp. 487-488 (German), E-9 p. 494 (the sets). French //e: Apple //e
//     Manuel de référence (1982), Table 2-3 pp. 15-16 (page images).
// [C] roms/ draws these glyphs at these codes, and the French half of
//     342-0326-a.f12 (kbd ROM) gives the French rows below.
#pragma once

#include "CharRomCatalog.h"

#include <cstdint>
#include <string>

namespace pom2::nationalkeys {

enum class Set : uint8_t { None, French, Canadian, German, British };

inline Set setFor(CharRomLocale l, SystemProfile p)
{
    // A //e set kept in the settings while a ][+ runs is not in use.
    if (!charRomFitsProfile(charRomEntry(l), p)) return Set::None;
    switch (l) {
        case CharRomLocale::AppleIIeFrench:
        case CharRomLocale::AppleIIeFrench8k_FR:              return Set::French;
        case CharRomLocale::AppleIIeFrenchCanadian:
        case CharRomLocale::AppleIIeFrenchCanadianUnenhanced: return Set::Canadian;
        case CharRomLocale::AppleIIeGerman:
        case CharRomLocale::AppleIIeGermanEnhanced:
        case CharRomLocale::AppleIIeGermanImproved:           return Set::German;
        case CharRomLocale::AppleIIeUK_Enhanced:
        case CharRomLocale::AppleIIeUK_Unenhanced:            return Set::British;
        default:                                              return Set::None;
    }
}

/// The code of one character (Latin-1 code point), or -1: not in this set.
/// Table E-9 prints the French $7C as a capital 'Ù'; E-3, the French manual
/// and the character ROMs have 'ù'.
inline int code(Set s, uint32_t c)
{
    if (s == Set::British) return c == 0xA3 ? 0x23 : -1;       // £
    if (s == Set::German) switch (c) {
        case 0xA7: return 0x40;   // §
        case 0xC4: return 0x5B;   // Ä
        case 0xD6: return 0x5C;   // Ö
        case 0xDC: return 0x5D;   // Ü
        case 0xE4: return 0x7B;   // ä
        case 0xF6: return 0x7C;   // ö
        case 0xFC: return 0x7D;   // ü
        case 0xDF: return 0x7E;   // ß
        default:   return -1;
    }
    if (s == Set::French || s == Set::Canadian) switch (c) {   // one glyph set
        case 0xA3: return 0x23;   // £
        case 0xE0: return 0x40;   // à
        case 0xB0: return 0x5B;   // °
        case 0xE7: return 0x5C;   // ç
        case 0xA7: return 0x5D;   // §
        case 0xE9: return 0x7B;   // é
        case 0xF9: return 0x7C;   // ù
        case 0xE8: return 0x7D;   // è
        case 0xA8: return 0x7E;   // ¨
        default:   return -1;
    }
    return -1;
}

/// What typing one host character sends: a code, two of them, or nothing.
/// Two: the Apple has no dead key. `^` and `¨` are keys like any other ($5E,
/// $7E: Tables E-3, E-4; E-5 for the German `^`) and no set holds 'ê', so the
/// two strokes a host composes into 'ê' are two characters there: `^e`.
inline std::string typed(Set s, uint32_t c)
{
    if (const int k = code(s, c); k >= 0) return std::string(1, static_cast<char>(k));
    if (s == Set::None || s == Set::British) return {};
    static constexpr struct { uint16_t c; char accent, letter; } kDead[] = {
        {0xC2, '^', 'A'}, {0xCA, '^', 'E'}, {0xCE, '^', 'I'}, {0xD4, '^', 'O'}, {0xDB, '^', 'U'},
        {0xE2, '^', 'a'}, {0xEA, '^', 'e'}, {0xEE, '^', 'i'}, {0xF4, '^', 'o'}, {0xFB, '^', 'u'},
        {0xC4, '~', 'A'}, {0xCB, '~', 'E'}, {0xCF, '~', 'I'}, {0xD6, '~', 'O'}, {0xDC, '~', 'U'},
        {0xE4, '~', 'a'}, {0xEB, '~', 'e'}, {0xEF, '~', 'i'}, {0xF6, '~', 'o'}, {0xFC, '~', 'u'},
        {0xFF, '~', 'y'} };
    for (const auto& d : kDead)   // '~' ($7E) draws '¨' in the French set, 'ß' in the German
        if (d.c == c && !(d.accent == '~' && s == Set::German)) return {d.accent, d.letter};
    return {};
}

/// The code of a national key pressed with Ctrl or an Apple key, for which
/// the host sends no character; `name` is the host's cap (UTF-8). -1: not one
/// of the keys below. Ctrl+Shift+`ç` follows Table E-3 and the keyboard ROM;
/// the 1982 French manual prints $39.
inline int chord(Set s, const char* name, bool ctrl, bool shift)
{
    if (!name) return -1;
    const auto b = [name](int i) { return static_cast<uint8_t>(name[i]); };
    if ((b(0) != 0xC2 && b(0) != 0xC3) || (b(1) & 0xC0) != 0x80 || b(2)) return -1;
    const uint16_t c = static_cast<uint16_t>((b(0) & 0x1F) << 6 | (b(1) & 0x3F));
    static constexpr struct { Set s; uint16_t c; uint8_t alone, ctrl, shift, both; } kKeys[] = {
        {Set::French,   0xE9, 0x7B, 0x7B, 0x32, 0x32},   // é 2
        {Set::French,   0xA7, 0x5D, 0x1D, 0x36, 0x1D},   // § 6
        {Set::French,   0xE8, 0x7D, 0x7D, 0x37, 0x37},   // è 7
        {Set::French,   0xE7, 0x5C, 0x1C, 0x39, 0x1C},   // ç 9
        {Set::French,   0xE0, 0x40, 0x00, 0x30, 0x00},   // à 0
        {Set::French,   0xF9, 0x7C, 0x7C, 0x25, 0x25},   // ù %
        {Set::Canadian, 0xE0, 0x40, 0x7F, 0x7D, 0x7F},   // à è
        {Set::Canadian, 0xF9, 0x7C, 0x7C, 0x5E, 0x5E},   // ù ^
        {Set::Canadian, 0xE9, 0x7B, 0x1C, 0x5C, 0x1C},   // é ç
        {Set::German,   0xDF, 0x7E, 0x7E, 0x3F, 0x3F},   // ß ?
        {Set::German,   0xFC, 0x7D, 0x1D, 0x5D, 0x1D},   // ü Ü
        {Set::German,   0xF6, 0x7C, 0x1C, 0x5C, 0x1C},   // ö Ö
        {Set::German,   0xE4, 0x7B, 0x1B, 0x5B, 0x1B} }; // ä Ä
    for (const auto& k : kKeys)
        if (k.s == s && k.c == c)
            return ctrl ? (shift ? k.both : k.ctrl) : (shift ? k.shift : k.alone);
    return -1;
}

/// A text to paste, its national characters turned into their codes. The rest
/// stays: Keyboard::pasteText types 'ê' without its accent. `text` must be
/// well-formed UTF-8.
inline std::string pasteText(Set s, const std::string& text)
{
    if (s == Set::None) return text;
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto b = static_cast<uint8_t>(text[i]);
        if ((b == 0xC2 || b == 0xC3) && i + 1 < text.size()) {
            const auto next = static_cast<uint8_t>(text[i + 1]);
            const int k = code(s, static_cast<uint32_t>((b & 0x1F) << 6 | (next & 0x3F)));
            if (k >= 0) { out += static_cast<char>(k); ++i; continue; }
        }
        out += text[i];
    }
    return out;
}

} // namespace pom2::nationalkeys
