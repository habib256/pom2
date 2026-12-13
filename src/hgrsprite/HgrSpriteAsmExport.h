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

// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// HGR sprite ↔ ca65 assembly — the pure text logic behind the HGR Sprite
// editor's "Export ASM" and the host's dev-sprite-library loader. One format,
// two directions, one source of truth: formatSpriteAsm writes exactly the
// `; slot … -- <name>` + `<name>_pat:` + `.byte $xx, …` catalogue format that
// dev/lib/gen2/sprites ships, and parseSpritesAsm is THE parser
// Pom1HgrPaintHost::devSprites feeds those files through — so an exported
// sprite is guaranteed to round-trip (pinned in POM2 by hgr_sprite_undo; POM1 pins it with sprite_asm_export_smoke).
// No GL/ImGui/emulator dependency; ports verbatim to POM2. Mirror of
// tmssprite/TmsSpriteAsmExport (row-major wBytes×hRows here vs native 8/32 B
// pattern slots there).

#ifndef HGRSPRITE_ASM_EXPORT_H
#define HGRSPRITE_ASM_EXPORT_H

#include <cstdint>
#include <string>
#include <vector>

namespace hgrsprite {

// All phases of one sprite share the same row stride. Phase N is
// placed at byte floor(X/7), with N = X % 7 (or X % 14 for colour).
struct SpritePhase {
    std::vector<uint8_t> pixels, mask;
};
SpritePhase shiftSprite(const std::vector<uint8_t>& src, int width, int rows,
                        int phase, int phases, bool opaque);

// One parsed `.byte` block: slot-comment/label name + raw sprite bytes.
struct AsmSprite {
    std::string name;
    std::vector<uint8_t> bytes;
};

// Sanitize a user-typed sprite name into a ca65-safe [a-z0-9_] identifier:
// lower-cased, runs of other characters collapse to one '_', leading/trailing
// '_' padding stripped, a digit-leading result gets a '_' prefix, and an empty
// result falls back to "sprite".
std::string sanitizeAsmName(const std::string& raw);

// Format a row-major wBytes×hRows HGR sprite (bit 0 = leftmost pixel) as a
// ca65 snippet in the dev-catalogue format: a `; slot 01/01 -- <name>` header
// comment, a `<name>_pat:` label, and hRows `.byte` lines of wBytes values.
// `note`, when non-empty, is emitted as one extra `; ` comment line before the
// slot header — the ×2 export uses it to record the chosen colour + the
// parity/blit-mode contract. It is documentation only: the doubled bytes already
// carry the colour, so parseSpritesAsm ignores the note and the round-trip holds.
std::string formatSpriteAsm(const std::string& name, int wBytes, int hRows,
                            const uint8_t* bytes, const std::string& note = "");

// Parse catalogue text: a ca65 label may share the first `.byte` line.
// Blocks with at least `minBytes` hex or decimal bytes are truncated to
// exactly that size. A malformed byte operand discards its block. The name comes
// from `; slot … -- name` or the label minus a trailing "_pat".
// minBytes = 48 for the bundled 3-byte × 16-row GEN2 HGR library.
std::vector<AsmSprite> parseSpritesAsm(const std::string& text, size_t minBytes);

} // namespace hgrsprite

#endif // HGRSPRITE_ASM_EXPORT_H
