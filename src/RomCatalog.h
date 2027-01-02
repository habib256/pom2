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

// RomCatalog — what every ROM POM2 looks for actually IS.
//
// Neither the repo nor a desktop package carries any firmware (2026-10-29,
// packaging/bundle.manifest); dumps are downloaded or imported into
// writableRomsDir() (RomFetch.h). The MACHINE firmware + character generator
// probe order lives in `SystemProfile.h` (`romProbeOrder` / `charRomProbeOrder`),
// which the ROM Status panel reads directly: a new profile needs no edit here.
//
// This table is the peripheral side. Each card probes its own candidates at its
// own plug site — SlotCardFactory.cpp, the cards' own files (ClockCard.cpp and
// the others that load their ROM themselves), UniDiskProcessor.cpp,
// CharRomCatalog.cpp for the cards' character sets — so keep the candidates here
// in the order that code tries them: a name missing here makes the panel call
// "missing" a dump the card is using. Most card ROMs are optional and degrade
// rather than fail, which `whenMissing` says.
//
// `size` is the only hard check: a Disk II PROM is 256 bytes and a Grappler+
// EPROM is 4 KB, full stop, so a mismatch is a wrong file, not a variant.
// CRC32 is shown for identification but only *asserted* where POM2 has a
// documented reference dump to compare against (see `knownCrc`).

#ifndef POM2_ROM_CATALOG_H
#define POM2_ROM_CATALOG_H

#include "Ssi263Native.h"

#include <cstdint>
#include <vector>

namespace pom2 {

/// What a missing dump does to the machine, shown by the ROM Status panel
/// (TODO G5-15).
enum class RomMissingEffect {
    Degraded,     ///< the card still works, one level down (a synthetic stub, a legacy path)
    Unavailable,  ///< the card refuses to plug
    Unused,       ///< nothing in POM2 reads it (an oracle, a future port)
};

/// One catalogued ROM: what it is, where POM2 looks, how big it must be.
struct RomCatalogEntry {
    const char* group;        ///< Section heading in the panel.
    const char* name;         ///< Human name of the part.
    /// Candidate paths, in the order the code probes them. The first that
    /// resolves through ResourcePaths is the one actually used.
    std::vector<const char*> candidates;
    /// Required byte size, or 0 when several are legitimate.
    std::size_t size;
    /// CRC32 of a dump POM2 can vouch for, or 0 when there is no reference
    /// to check against — in that case the panel reports the checksum as
    /// identification only and passes no judgement on it.
    std::uint32_t knownCrc;
    const char* knownCrcLabel; ///< What that CRC identifies. May be empty.
    /// What POM2 does when none of the candidates resolve.
    const char* whenMissing;
    RomMissingEffect effect;
};

/// The peripheral-side catalogue. Machine + character ROMs come from
/// `profileConfig()`, not from here.
inline const std::vector<RomCatalogEntry>& romCatalog()
{
    static const std::vector<RomCatalogEntry> kEntries = {
        // ─── Disk II ──────────────────────────────────────────────────────
        { "Disk II (5.25\")", "Boot PROM, 16-sector (Apple 341-0027-A)",
          // [D] MAME src/devices/bus/a2bus/a2diskiing.cpp:42 @ mame0289:
          // 341-0027-a.p5, CRC ce7144f6 (also the local dump's, 2026-12-22).
          { "roms/disk2.rom" }, 256, 0xCE7144F6u, "MAME a2diskiing (341-0027-a.p5)",
          "POM2's own boot PROM boots DOS 3.3 and ProDOS disks; a copy "
          "protection that relies on Apple's exact PROM may not boot.",
          RomMissingEffect::Degraded },
        { "Disk II (5.25\")", "P6 sequencer PROM, 16-sector (Apple 341-0028-A)",
          { "roms/diskii_p6.rom" }, 256, 0, "",
          "Falls back to the legacy 32-cycle nibble gate for .dsk/.po/.nib, "
          "and to POM2's own sequencer for WOZ, which reads and writes like "
          "Apple's for every standard RWTS.",
          RomMissingEffect::Degraded },
        { "Disk II (5.25\")", "Boot PROM, 13-sector (Apple 341-0009)",
          { "roms/disk2_13.rom" }, 256, 0, "",
          "POM2's own 13-sector boot PROM boots DOS 3.2-era disks; a copy protection that relies on Apple's exact PROM may not boot.",
          RomMissingEffect::Degraded },
        { "Disk II (5.25\")", "P6 sequencer PROM, 13-sector (Apple 341-0010)",
          { "roms/diskii_p6_13.rom" }, 256, 0, "",
          "Nothing: 13-sector disks are read through the 16-sector P6 (or POM2's own sequencer); this dump is kept for sessions and reference only.",
          RomMissingEffect::Unused },

        // ─── Storage cards ────────────────────────────────────────────────
        { "Storage cards", "Apple II SCSI Card Rev C (341-0437-A)",
          { "roms/341-0437-a.bin" }, 16384, 0x5AFF85D3u, "MAME a2scsi",
          "The Rev C requires this firmware to plug.", RomMissingEffect::Unavailable },
        { "Storage cards", "UniDisk 3.5 drive processor (8 KB)",
          { "roms/unidisk.bin" }, 8192, 0x819B265Du, "apple2.org.za UniDisk 3.5 ROM",
          "The Liron card's UniDisk drives answer their block calls without it; "
          "a program that downloads code into the drive (SmartPort CONTROL "
          "$05-$07) gets an error.", RomMissingEffect::Degraded },
        { "Storage cards", "Liron / SmartPort controller (4 KB)",
          { "roms/liron.rom" }, 4096, 0, "",
          "The SmartPort block card uses synthetic firmware; the separate "
          "Liron/IWM card cannot plug without this ROM.",
          RomMissingEffect::Degraded },
        { "Storage cards",
          "Apple II 3.5\" Disk Controller / SuperDrive (341-0438-A)",
          { "roms/341-0438-a.bin" }, 32768, 0xC73FF25Bu,
          "MAME a2superdrive (CRC c73ff25b)",
          "POM2's SuperDrive slot uses a synthetic ProDOS block service and "
          "does not execute this ROM; pom2_headless --superdrive-800 does.",
          RomMissingEffect::Unused },
        { "Reference dumps (oracle only)",
          "//e international keyboard decode ROM (342-0326-A, FR)",
          { "roms/342-0326-a.f12" }, 2048, 0xF04970A9u,
          "MAME apple2eefr (BAD_DUMP upstream: FR half + QWERTY UK half)",
          "Nothing — POM2 maps host keys directly and has no keyboard-decode "
          "ROM. Present only so the MAME PAL //e oracle romset is complete.",
          RomMissingEffect::Unused },
        { "Storage cards", "CFFA 2.0 firmware, 65C02 build",
          { "roms/cffa20eec02.bin" }, 4096, 0xFB3726F8u,
          "dreher.net Run6_CDROM.zip",
          "The CFFA card uses the 6502 build (cffa20ee02.bin) instead; with "
          "neither build installed the slot stays empty.",
          RomMissingEffect::Degraded },
        { "Storage cards", "CFFA 2.0 firmware, 6502 build",
          { "roms/cffa20ee02.bin" }, 4096, 0x3ECAFCE5u,
          "dreher.net Run6_CDROM.zip",
          "A 65C02 machine uses the 65C02 build (cffa20eec02.bin) instead; "
          "a 6502 machine cannot run that one, and its slot stays empty "
          "without this build.",
          RomMissingEffect::Degraded },

        // ─── Printer / input / clock ──────────────────────────────────────
        { "Other cards", "Grappler+ parallel printer EPROM (Orange Micro)",
          { "roms/grappler_plus.bin", "roms/grappler+.bin",
            "roms/grappler.bin" }, 4096, 0, "",
          "The card plugs with a synthetic stub ROM: PR#n still prints, but "
          "software that looks for the real firmware (AppleWorks' "
          "\"Printer = Grappler+\") will not find it.",
          RomMissingEffect::Degraded },
        { "Other cards", "TransWarp accelerator ROM v1.4 (Applied Engineering)",
          { "roms/ae_transwarp_1.4.bin",
            "roms/ae transwarp rom v1.4.bin" }, 4096, 0xAFE37F55u, "MAME warprom",
          "The card still accelerates without it — the ROM is the card's "
          "boot firmware (power-on RAM/ROM test, language-card setup), "
          "overlaid on $F000-$FFFF until it writes $C072 itself. Without it "
          "the machine boots straight into the Apple ROM, untested.",
          RomMissingEffect::Degraded },
        { "Other cards", "Memory Expansion Card \"Slinky\" firmware (Apple 341-0344A)",
          { "roms/slinky_341-0344a.bin" }, 4096, 0x1E994E17u, "MAME a2memexp",
          "The card does not plug: the slot stays empty. Its firmware is the "
          "ProDOS block driver that serves the RAM disk, and POM2 has no "
          "synthetic stand-in for it.",
          RomMissingEffect::Unavailable },
        { "Other cards", "PCPI Applicard Z80 boot ROM v9",
          { "roms/applicard_v9.bin" }, 2048, 0x1D461000u, "MAME a2aplcrd (applicard-v9.bin)",
          "The card does not plug: its Z80 boots from this ROM and has "
          "nothing else to run.",
          RomMissingEffect::Unavailable },
        { "Other cards", "CCS 7710 serial PROM 7710-03 (high, U5)",
          { "roms/ccs7710_03h.u5" }, 256, 0xA2CDB6BDu, "MAME ccs7710 (7710-03h.u5)",
          "The card runs POM2's own firmware page instead (compared against these "
          "PROMs by ccs7710_card).",
          RomMissingEffect::Degraded },
        { "Other cards", "CCS 7710 serial PROM 7710-03 (low, U6)",
          { "roms/ccs7710_03l.u6" }, 256, 0x18E3983Fu, "MAME ccs7710 (7710-03l.u6)",
          "Goes with the high PROM above.",
          RomMissingEffect::Degraded },
        { "Other cards", "DAN ][ Controller EPROM",
          { "roms/dan2_eprom.bin" }, 512, 0xB1C3860Fu, "ThorstenBr DAN ][",
          "The card serves POM2's own slot page instead (same ID bytes, a ProDOS "
          "driver and a boot).",
          RomMissingEffect::Degraded },
        { "Other cards", "Videx UltraTerm firmware (original, frm_b537)",
          { "roms/videx_ultraterm_frm_b537.bin" }, 4096, 0x1E85A93Eu, "MAME a2ulttrm",
          "The UltraTerm does not plug unless the enhanced-//e set below is "
          "there and the machine is a //e.",
          RomMissingEffect::Unavailable },
        { "Other cards", "Videx UltraTerm character ROM (original, chs_7859)",
          { "roms/videx_ultraterm_chs_7859.bin" }, 4096, 0xEBE8F333u, "MAME a2ulttrm",
          "Goes with the original firmware above.",
          RomMissingEffect::Unavailable },
        { "Other cards", "Videx UltraTerm firmware (enhanced //e, frm_b5c9)",
          { "roms/videx_ultraterm_enh_frm_b5c9.bin" }, 4096, 0xB71E05E0u, "MAME a2ultrme",
          "A //e uses the original set instead (lo-res glyphs where this "
          "one has MouseText).",
          RomMissingEffect::Degraded },
        { "Other cards", "Videx UltraTerm character ROM (enhanced //e, chs_5604)",
          { "roms/videx_ultraterm_enh_chs_5604.bin" }, 4096, 0x3FB4E90Au, "MAME a2ultrme",
          "Goes with the enhanced firmware above.",
          RomMissingEffect::Degraded },
        { "Other cards", "Super Serial Card EPROM (Apple 341-0065-A)",
          { "roms/ssc_341-0065-a.bin", "roms/341-0065-a.bin", "roms/SSC.rom" },
          2048, 0xB7539D4Cu, "MAME a2ssc (CRC b7539d4c)",
          "The card plugs with POM2's hand-written slot ROM: PR#n / IN#n, "
          "the Pascal 1.1 entries and the telnet bridge still work, but the "
          "Apple firmware's Ctrl-A / Ctrl-I commands, its printer mode and "
          "its DIP-switch-driven setup do not exist.",
          RomMissingEffect::Degraded },
        { "Other cards", "Grappler EPROM, the original 1981 card (Orange Micro)",
          { "roms/grappler_eps-1.bin" }, 2048, 0x862773CBu, "MAME a2grappler",
          "The original Grappler refuses to plug — its ROM is the card.",
          RomMissingEffect::Unavailable },
        { "Other cards", "Apple Parallel Interface PROM (341-0057)",
          { "roms/341-0057.bin" }, 512, 0x0A6B084Bu, "MAME a2pic",
          "The Apple Parallel Interface refuses to plug — its PROM is the card.",
          RomMissingEffect::Unavailable },
        // Videx Videoterm ([D] MAME `a2videoterm`, a2videoterm.cpp:44-64 @ mame0289, the ROM_START block; the same lines @ mame0287 and mame0288). The
        // factory tries the 60 Hz firmware first, then the 50 Hz one.
        // [C] In the mapped 1 KiB the dumps differ only at +$A1/$A5/$A6/$A8
        // (CRTC R0/R4/R5/R7). Both program 80 columns, 24 rows and 9 rasters.
        { "Other cards", "Videx Videoterm firmware v2.4, 60 Hz (clone card, 2 KB)",
          { "roms/videx_videoterm_v24_60hz.bin" }, 2048, 0x5776FA24u,
          "MAME a2videoterm BIOS 0 (6.ic6.bin)",
          "The Videoterm falls back to the 50 Hz v2.4 firmware below (the "
          "two differ only in the CRTC timing table: the cursor blinks at "
          "the other rate). With neither dump the card is not offered.",
          RomMissingEffect::Degraded },
        { "Other cards", "Videx Videoterm firmware v2.4, 50 Hz (1 KB)",
          { "roms/videx_videoterm_v24_50hz.bin" }, 1024, 0xBBE3BB28u,
          "MAME a2videoterm BIOS 1 (videx videoterm rom 2.4.bin)",
          "Only a fallback for the 60 Hz dump above — nothing changes while "
          "that one is present. With neither dump the card is not offered.",
          RomMissingEffect::Degraded },
        { "Other cards", "Videx Videoterm character ROM, normal set",
          { "roms/videx_videoterm_char_normal.bin" }, 2048, 0x87F89F08u,
          "MAME a2videoterm (videx videoterm character rom normal.bin)",
          "The Videoterm refuses to plug — its 80 columns have no glyphs.",
          RomMissingEffect::Unavailable },
        { "Other cards", "Videx Videoterm character ROM, inverse set",
          { "roms/videx_videoterm_char_inverse.bin" }, 2048, 0x8A497A48u,
          "MAME a2videoterm (4.ic4.bin)",
          "The card derives the alternate set as the bitwise inverse of the "
          "normal one — identical on every raster it displays.",
          RomMissingEffect::Degraded },
        { "Other cards", "Videx Videoterm character ROM, ASCII uppercase",
          { "roms/videx_videoterm_char_normal_uppercase.bin" }, 2048, 0x3D94A7A4u,
          "MAME a2vidtrm.zip (videx videoterm character rom normal uppercase.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Other cards", "Videx Videoterm character ROM, APL",
          { "roms/videx_videoterm_char_apl.bin" }, 2048, 0x1ADB704Eu,
          "MAME a2vidtrm.zip (videx videoterm character rom apl.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Other cards", "Videx Videoterm character ROM, Epson block graphics",
          { "roms/videx_videoterm_char_epson.bin" }, 2048, 0x0C6EF8D0u,
          "MAME a2vidtrm.zip (videx videoterm character rom epson.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Other cards", "Videx Videoterm character ROM, French",
          { "roms/videx_videoterm_char_french.bin" }, 2048, 0x266AA837u,
          "MAME a2vidtrm.zip (videx videoterm character rom french.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Other cards", "Videx Videoterm character ROM, German",
          { "roms/videx_videoterm_char_german.bin" }, 2048, 0xDF7324FAu,
          "MAME a2vidtrm.zip (videx videoterm character rom german.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Other cards", "Videx Videoterm character ROM, Katakana",
          { "roms/videx_videoterm_char_katakana.bin" }, 2048, 0xB728690Eu,
          "MAME a2vidtrm.zip (videx videoterm character rom katakana.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Other cards", "Videx Videoterm character ROM, Spanish",
          { "roms/videx_videoterm_char_spanish.bin" }, 2048, 0x439EAC08u,
          "MAME a2vidtrm.zip (videx videoterm character rom spanish.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Other cards", "Videx Videoterm character ROM, Super/subscript",
          { "roms/videx_videoterm_char_super_and_subscript.bin" }, 2048, 0x08B7C538u,
          "MAME a2vidtrm.zip (videx videoterm character rom super and subscript.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Other cards", "Videx Videoterm character ROM, Symbol (suspect dump)",
          { "roms/videx_videoterm_char_symbol.bin" }, 2048, 0x82BCE582u,
          "MAME a2vidtrm.zip (videx videoterm character rom symbol.bin)",
          "This optional character set is unavailable in Slot Configuration.", RomMissingEffect::Unused },
        { "Keyboard", "Apple //e keyboard encoder",
          { "roms/341-0132-d.e12" }, 2048, 0xC506EFB9u,
          "MAME apple2ee.zip (341-0132-d.e12)",
          "Optional reference for keyboard mapping tests.", RomMissingEffect::Unused },
        { "Keyboard", "Apple //c keyboard encoder",
          { "roms/342-0132-c.e12" }, 2048, 0xE47045F4u,
          "MAME apple2e.zip (342-0132-c.e12)",
          "Optional reference for keyboard mapping tests.", RomMissingEffect::Unused },
        { "Other cards", "Mouse card slot EPROM (Apple 341-0270-C)",
          // [D] MAME src/devices/bus/a2bus/mouse.cpp:146 @ mame0289:
          // 341-0270-c.4b, CRC 0bcd1e8e (also the local dump's, 2026-12-22).
          { "roms/mouse_341-0270-c.bin" }, 2048, 0x0BCD1E8Eu, "MAME a2mouse (341-0270-c.4b)",
          "Neither mouse card can be plugged (both variants need it).",
          RomMissingEffect::Unavailable },
        { "Other cards", "Mouse card 6805 MCU ROM (Apple 341-0269)",
          // [D] MAME src/devices/bus/a2bus/mouse.cpp:149 @ mame0289:
          // 341-0269.2b, CRC 94067f16 (also the local dump's, 2026-12-22).
          { "roms/mouse_341-0269.bin" }, 2048, 0x94067F16u, "MAME a2mouse (341-0269.2b)",
          "The MAME-faithful mouse card refuses to plug; the AppleWin HLE "
          "variant, which only needs the slot EPROM, still works.",
          RomMissingEffect::Unavailable },
        { "Other cards",
          "Apple II Workstation Card firmware (341-0358-A, 64 KB)",
          { "roms/341-0358-A.bin", "roms/341-0358-a.bin" }, 65536, 0x63819DCBu,
          "sha1 59c8e8c88bac5c31ada1306b412edfcf5912a720",
          "The Workstation Card refuses to plug — the slot is left empty. Its "
          "Apple II side sits at file offsets 0xC400 ($Cn00 page) and "
          "0xC800-0xCFFF (expansion ROM); the card's own 65C02 runs the upper "
          "32 KB (docs/printer_plan_2.md \u00a7 5.1).",
          RomMissingEffect::Unavailable },

        { "Other cards", "Videx LOWER CASE CHIP character generator (1980)",
          { "roms/Videx Lower Case Chip ROM.bin" }, 2048, 0x00F68076u,
          "sha1 447874fe0850c8add3fd5b13fa98f6648fe6f999",
          "The Videx entry disappears from the character-set picker; the "
          "II/II+ keeps its stock uppercase-only generator, which is what "
          "the machine shipped with.",
          RomMissingEffect::Unavailable },

        { "Other cards", "Votrax SC-01A phoneme ROM", {"roms/sc01a.bin"}, 512, 0xFC416227u,
          "sha256 854f7d07fa0cd09afb06dc86216456f47e1a07bbd03810b4161dba2e49055dc4",
          "The Sound/Speech I plays music without speech.", RomMissingEffect::Degraded },

        // SSI-263A parameter ROM (Ssi263Native.h). The image Appletini ONE
        // calls `ssi263a.bin`: 512 bytes of table + 1536 zero bytes. [D] Transcribed
        // by Henri Asseily from die photos (same note @ eb4bf97dfb); its targets agree with two independent
        // SSI-263P die reads on every bit but 16 amplitude nibbles, and a
        // recording of two SSI 263 AP chips favours THIS file on those 16
        // ([A], as Appletini reports it — docs/SSI263_SC02_ROM_FORMAT.md
        // @ d225b751). In POM2's firmware archive since 2026-12-17.
        { "Other cards", "SSI-263A speech chip parameter ROM (2 KiB)",
          { Ssi263NativeVoice::kRomPath }, Ssi263NativeVoice::kImageBytes,
          Ssi263NativeVoice::kImageCrc32,
          "sha256 9c3bba73319e1ed3652c85dac19874df04cbb72e62fdd63d6cbd7b34ff81f941",
          "The SSI 263 (Mockingboard C / Sound II, Phasor, SSI263 card) speaks with "
          "the recorded phonemes, which ignore its pitch, rate, articulation "
          "and filter registers; the chip-model voice is not offered.",
          RomMissingEffect::Degraded },

        { "Other cards", "ThunderClock+ slot ROM (Thunderware)",
          { "roms/thunderclock_u9_v1.3.bin", "roms/thunderclock_u9.bin",
            "roms/thunderclock.rom",
            // The upstream markadev filename, which ClockCard::tryLoadDump
            // probes too.
            "roms/Thunderware_REV_1.3_ROM_U9.bin" }, 0, 0, "",
          "The clock card runs its synthetic ROM — ProDOS still reads the "
          "date, but the real firmware entry points are absent.",
          RomMissingEffect::Degraded },
    };
    return kEntries;
}

}  // namespace pom2

#endif  // POM2_ROM_CATALOG_H
