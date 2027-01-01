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

#include "RomFetch.h"
#include "ZipMember.h"

#include "AtomicFileReplace.h"
#include "ChildProcess.h"
#include "Logger.h"
#include "Pom2Build.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#else
#include <process.h>
#endif

namespace fs = std::filesystem;

namespace pom2 {

namespace {

// [D] MAME apple2e.cpp:5608-5609 @ mame0289 keeps the unenhanced //e firmware as two 8 KB
// chips; POM2 probes the single 16 KB image, which is the CD ROM followed by the EF ROM.
const char* kApple2eUnenhChips[] = {
    "342-0134-a.64",
    nullptr,
};

// Every entry is a LOOSE file under bios/Apple/Apple II, except those
// that only exist inside a MAME romset, among them the mouse slot eprom (a2mouse.zip), the
// Super Serial Card EPROM (a2ssc.zip), the original Grappler EPROM
// (a2grappler.zip), the Apple Parallel Interface PROM (a2pic.zip) and the
// unenhanced //e firmware (apple2e.zip, two chips concatenated).
// RetroBIOS PR #75 (merged 2026-09-14)
// added the //c / //c+ firmware, the card ROMs and the European character
// generators POM2 was missing, and published loose copies of the dumps this
// file used to extract from a2cffa02 / a2grapplerplus / a2superdrive — so
// the common path no longer needs a zip at all (and no path needs `unzip`
// or `tar` on the host: zips are read in-process, see unpackZipMember).
// Those loose copies were dropped from RetroBIOS's `main` on 2026-10-20, so
// every URL below goes through POM2_RETROBIOS_RAW, a pinned commit
// (RomFetch.h lists the pins and says how to move one).
const std::vector<RomFetchEntry>& catalogStorage()
{
    static const std::vector<RomFetchEntry> k = {
        // ── Machine firmware ──────────────────────────────────────────
        { "roms/apple2o.rom", "Apple ][ Original", 12288,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2o.rom",
          nullptr, nullptr, 0u, nullptr,
          "68d9db6bb4c305d40c3fa89fa0f2d7b7f71516a9431e3138859f23bc5bddb2d1", 0u },
        // apple2-asoft-auto.rom, not RetroBIOS's apple2.rom: same length,
        // different firmware (the Integer/autostart mix). The digest below
        // is POM2's own generic fallback — Applesoft + autostart — so the
        // old URL was rejected on every run.
        { "roms/apple2.rom", "Apple ][ generic fallback (Applesoft autostart)", 12288,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2-asoft-auto.rom",
          nullptr, nullptr, 0u, nullptr,
          "fc3e9d41e9428534a883df5aa10eb55b73ea53d2fcbb3ee4f39bed1b07a82905", 0u },
        { "roms/apple2p.rom", "Apple ][+", 20480,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2p.rom",
          nullptr, nullptr, 0u, nullptr,
          // RetroBIOS now publishes the combined 20 KB dump next to the
          // six-chip apple2p.zip, and it is byte for byte the one POM2
          // ships — so this entry finally has a digest to gate on instead
          // of downloading a DIFFERENT (12 KB) II+ image than the local
          // file it was comparing against (bug hunt #10).
          "a0598e897da1497d0da39e3296953ebc173de80490900734f12742195636d145",
          // ↑ the CORRECTED dump since 2026-11-19 (RELEASE-012): $FFFE/$FFFF
          // = $40 $FA, F8 page CRC 079589c4, as served by pom2_firm_202611.
          // RetroBIOS serves it too since its PR #90 (merged 2026-12-30). A
          // tree that holds the old $FF59 file (92c4bef6…) keeps working
          // through RomErrata.h.
          // …and a tree that already holds the 12 KB six-chip image POM2
          // used to assemble from that zip still counts as complete: it is
          // a legitimate II+ firmware, so do not overwrite it.
          12288u },
        { "roms/apple2e.rom", "Apple //e Enhanced", 32768,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e.rom",
          nullptr, nullptr, 0u, nullptr,
          "c17bc38c75ba96c33a30c688a1efd60144811073423533fe7f8453cdd9457aab", 0u },
        // NOT RetroBIOS's loose AppleIIe.rom: that is a DIFFERENT 16 KB //e
        // dump, so the digest below — which is the firmware POM2 ships and
        // boots — rejected every download this entry ever made. MAME keeps
        // the unenhanced //e as two 8 KB chips; the image POM2 probes is
        // 342-0135-B ($C000-$DFFF) then 342-0134-A ($E000-$FFFF).
        { "roms/apple2e_unenh.rom", "Apple //e Unenhanced (two 8 KB chips)", 16384,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e.zip",
          "342-0135-b.64", kApple2eUnenhChips, 0u, nullptr,
          "1fb812584c6633fa16b77b20915986ed1178d1e6fc07a647f7ee8d4e6ab9d40b", 0u },
        { "roms/apple2c-32Kv0.rom", "Apple //c (ROM 0/3/4, 32 KB)", 32768,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2c-32Kv0.rom",
          nullptr, nullptr, 0u, nullptr,
          "d65bbf97058b9cdce8eaebf74124048e3b4e42dca1bd42be316747bbc27dc124", 0u },
        { "roms/apple2c-16K.rom", "Apple //c (ROM 255, 16 KB)", 16384,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2c-16K.rom",
          nullptr, nullptr, 0u, nullptr,
          "3ca1c8a27bf111aa0f4dc9372c5e6404457adb9a458ce32ae4b03a7e989e0c76", 0u },
        { "roms/3420033a.256", "Apple //c UniDisk 3.5 (342-0033-A)", 32768,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/3420033a.256",
          nullptr, nullptr, 0u, nullptr,
          "678d5c9d374664d2ee94ba9c9564d26a917b31116b07c46df30a3e82c640885b", 0u },
        { "roms/apple2cp.rom", "Apple //c Plus (ROM X4)", 32768,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2cp.rom",
          nullptr, nullptr, 0u, nullptr,
          "5a62070f6a0b07784681d4df4bf2ce88b2809bec0cbaa65fcb963e804ed60374", 0u },

        // ── Character generators ──────────────────────────────────────
        { "roms/apple2_char.rom", "II/II+ character ROM", 2048,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2-character.rom",
          nullptr, nullptr, 0u, nullptr,
          "08f5d22230481019844492dde0a29a018cb193712a9e4a43770a3870608f28de", 0u },
        { "roms/apple2e_char.rom", "//e Enhanced character ROM", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e-character.rom",
          nullptr, nullptr, 0u, nullptr,
          "52c3b87900ac939f6525402cab1ccfd8f8259290fc6df54da48fb4c98ae3ed0f", 0u },
        // Same bytes, second name: CharRomCatalog's "US Enhanced" picker
        // entry probes apple2e_char_us.rom, so a tree that only got
        // apple2e_char.rom lost that row from the dropdown. Likewise the
        // //e UNENHANCED profile's first char probe is apple2e_char_2k.rom,
        // not the apple2e_char_us_unenh.rom this catalogue already fetched.
        { "roms/apple2e_char_us.rom", "//e US Enhanced (342-0265-A)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e-character.rom",
          nullptr, nullptr, 0u, nullptr,
          "52c3b87900ac939f6525402cab1ccfd8f8259290fc6df54da48fb4c98ae3ed0f", 0u },
        { "roms/apple2e_char_us_unenh.rom", "//e Unenhanced character ROM", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2eu-character.rom",
          nullptr, nullptr, 0u, nullptr,
          "ed5bdd4afa509134e85f1d020685af7ff50e279226eb869a17825b471cc1634c", 0u },
        { "roms/apple2e_char_2k.rom", "//e Unenhanced char ROM (profile probe)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2eu-character.rom",
          nullptr, nullptr, 0u, nullptr,
          "ed5bdd4afa509134e85f1d020685af7ff50e279226eb869a17825b471cc1634c", 0u },

        // ── International character sets (the picker's locale rows) ───
        { "roms/apple2e_char_fr.rom", "//e French (4 KB)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_fr.rom",
          nullptr, nullptr, 0u, nullptr,
          "52d8e46b487a617c288caaf12ab7ad6cb81030b6ab92419f9a2e19c43d765566", 0u },
        { "roms/apple2e_char_frca.rom", "//e French Canadian Enhanced", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_frca.rom",
          nullptr, nullptr, 0u, nullptr,
          "56479cbec4767651c62a4d0f61e6ed103395216f2b86eddba74d85495dd71cc4", 0u },
        { "roms/apple2e_char_uk.rom", "//e UK Enhanced (342-0273-A)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_uk.rom",
          nullptr, nullptr, 0u, nullptr,
          "d55bd5391485cd78c68c71408f09bd088e82a73d179a0a25820067a0c1554acd", 0u },
        { "roms/apple2e_char_uk_unenh.rom", "//e UK Unenhanced (341-0160-A)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_uk_unenh.rom",
          nullptr, nullptr, 0u, nullptr,
          "f2199fbfb473e98a8c3fb7e7c3312faaf76b4b010b02c655b662e5f87dc997f3", 0u },
        { "roms/apple2e_char_de.rom", "//e German (341-0161-A)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_de.rom",
          nullptr, nullptr, 0u, nullptr,
          "b92576b4fa994384501078ff99963b53cfa98eff4bb641eb61649d484a469315", 0u },
        { "roms/apple2e_char_de_improved.rom", "//e German Improved", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_de_improved.rom",
          nullptr, nullptr, 0u, nullptr,
          "0e32ab131e3932fc61c0a5f0f5509b4c37ab8db6239027f5955d47feba56d39f", 0u },
        // The FR-Canadian UNENHANCED row: the dump roms/ ships under that
        // name is byte for byte RetroBIOS's apple2e_char_fr.rom (same
        // SHA-256), so that object is the one that reproduces it.
        { "roms/apple2e_char_frca_unenh.rom", "//e French Canadian Unenhanced (341-0168-A)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_fr.rom",
          nullptr, nullptr, 0u, nullptr,
          "52d8e46b487a617c288caaf12ab7ad6cb81030b6ab92419f9a2e19c43d765566", 0u },
        { "roms/apple2e_char_us_mt_iigs.rom", "//e/c US Enhanced (MouseText IIgs)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_us_mt_iigs.rom",
          nullptr, nullptr, 0u, nullptr,
          "097cd3500afe6c15d710d2e96af539a8e5065853986289294aac08ee7a1f070a", 0u },
        { "roms/apple2e_char_reactive.rom", "//e/c ReActive (custom)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_reactive.rom",
          nullptr, nullptr, 0u, nullptr,
          "49716e2804b119810c22ab668ae37cebadf0cd53bc8911b5f17c4a62a3acb514", 0u },
        // The genuine 342-0274-A: ONE 8 KB part holding both the FR and the
        // US bank, which is why CharRomCatalog offers it as two rows.
        { "roms/342-0274-a.e9", "//e French 342-0274-A (8 KB, both banks)", 8192,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/342-0274-a.e9",
          nullptr, nullptr, 0u, nullptr,
          "d4d29771658372c6ab5d18ff3bdab6b3b2b02b8de30ed6b021efb8a415192432", 0u },
        { "roms/apple2e_char_ft_blockascii.rom",
          "//e French Touch Block ASCII (custom)", 8192,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/apple2e_char_ft_blockascii.rom",
          nullptr, nullptr, 0u, nullptr,
          "c69c8e1eb26923c5df03d3507fdf86c5f768283a924a5fffdd80377cf2339321", 0u },
        { "roms/Videx Lower Case Chip ROM.bin",
          "Videx LOWER CASE CHIP (II/II+)", 2048,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/Videx%20Lower%20Case%20Chip%20ROM.bin",
          nullptr, nullptr, 0x00F68076u, "sha1 447874fe0850c8add3fd5b13fa98f6648fe6f999",
          "6a516bcd96382597af7a498fb1da7547490c830db0f9d22d541fb065b9cd048b", 0u },

        // ── Disk II ───────────────────────────────────────────────────
        // [D] MAME a2diskiing.cpp:42 @ mame0289 (341-0027-a.p5).
        { "roms/disk2.rom", "Disk II boot PROM 16-sector", 256,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/disk2-16boot.rom",
          nullptr, nullptr, 0xCE7144F6u, "MAME a2diskiing (341-0027-a.p5)",
          "de1e3e035878bab43d0af8fe38f5839c527e9548647036598ee6fe7ec74d2a7d", 0u },
        { "roms/diskii_p6.rom", "Disk II P6 sequencer 16-sector", 256,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/DiskII/state-machine-16.rom",
          nullptr, nullptr, 0u, nullptr,
          "e5e30615040567c1e7a2d21599681f8dac820edbdcda177b816a64d74b3a12f2", 0u },
        { "roms/disk2_13.rom", "Disk II boot PROM 13-sector", 256,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/DiskII/boot-13.rom",
          nullptr, nullptr, 0u, nullptr,
          "2d2599521fc5763d4e8c308c2ee7c5c4d5c93785b8fb9a4f7d0381dfd5eb60b6", 0u },
        { "roms/diskii_p6_13.rom", "Disk II P6 sequencer 13-sector", 256,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/DiskII/state-machine-13.rom",
          nullptr, nullptr, 0u, nullptr,
          "383c55f5333cbfde39dd41528186631e5aca2eddfec30716344f03b6a4d44655", 0u },

        // ── Cards ─────────────────────────────────────────────────────
        { "roms/liron.rom", "Liron / Apple II 3.5 SmartPort controller", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/liron.rom",
          nullptr, nullptr, 0u, nullptr,
          "42c1ae66c6bec932669239599eb8989a5364752d56fa5c8997bb23d8dfc0b657", 0u },
        { "roms/cffa20ee02.bin", "CFFA 2.0 (6502)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/cffa20ee02.bin",
          nullptr, nullptr, 0x3ECAFCE5u, "dreher.net Run6_CDROM.zip",
          "3d7f6918f9af3828f5a6299299a817df0d354ee62e547bc0238755de66162a88", 0u },
        { "roms/cffa20eec02.bin", "CFFA 2.0 (65C02)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/cffa20eec02.bin",
          nullptr, nullptr, 0xFB3726F8u, "dreher.net Run6_CDROM.zip",
          "a08cb25ad80054649ee5fcb620e01ed56f025acb28c753bc28dd187a1d149cab", 0u },
        { "roms/thunderclock_u9_v1.3.bin", "ThunderClock+ slot ROM v1.3", 2048,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/thunderclock_u9_v1.3.bin",
          nullptr, nullptr, 0u, nullptr,
          "ecca793179427fdd193373080bf23e49a95743bd7b5e0b218c747663938b6c03", 0u },
        { "roms/ae_transwarp_1.4.bin", "TransWarp ROM v1.4 (Applied Engineering)", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/ae_transwarp_1.4.bin",
          nullptr, nullptr, 0xAFE37F55u, "MAME warprom",
          "bcbb1a3bab083b0c2988b502f5e024ff4346fab5dbf09276b32724693bcbd0e9", 0u },
        { "roms/grappler_plus.bin", "Grappler+ EPROM 3.1", 4096,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/grappler_plus.bin",
          nullptr, nullptr, 0u, nullptr,
          "9be4dea7722ad8928aee64c2ae708f365a6d66c50a63bff8a3c1a4e7596d44c6", 0u },
        // [D] MAME mouse.cpp:149 @ mame0289 (341-0269.2b).
        { "roms/mouse_341-0269.bin", "Mouse card 6805 MCU", 2048,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/mouse_341-0269.bin",
          nullptr, nullptr, 0x94067F16u, "MAME a2mouse (341-0269.2b)",
          "66480812edad5f6bd70349949cf8bd8fbafee2dc8bf396541d4e78bac2629ec0", 0u },
        // RetroBIOS has no loose copy of the mouse SLOT eprom, only MAME's a2mouse
        // romset (read in-process, ZipMember.h).
        // [D] MAME mouse.cpp:146 @ mame0289 (341-0270-c.4b).
        { "roms/mouse_341-0270-c.bin", "Mouse card slot EPROM", 2048,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2mouse.zip",
          "341-0270-c.4b", nullptr, 0x0BCD1E8Eu, "MAME a2mouse (341-0270-c.4b)",
          "7f8e50c0e8a409991264201f9300f109b872b68e09c43f3e6c26af35fd8b89af", 0u },
        // Same story for the Super Serial Card EPROM: RetroBIOS only has it
        // inside MAME's a2ssc romset (which bundles every a2bus serial card).
        // The two A2 File Cmd needed to detect: the original Grappler and
        // the Apple Parallel Interface, each from its MAME romset.
        { "roms/grappler_eps-1.bin", "Grappler (1981) EPROM", 2048,
          POM2_RETROBIOS_RAW "bios/Arcade/MAME/a2grappler.zip",
          "eps-1_c1981.u6", nullptr, 0x862773CBu, "MAME a2grappler",
          "4cce25c87ba4dd396919ce82f8567894225519c3d9db76c5667760f77054694f", 0u },
        { "roms/341-0057.bin", "Apple Parallel Interface PROM (341-0057)", 512,
          POM2_RETROBIOS_RAW "bios/Arcade/MAME/a2pic.zip",
          "341-0057.7b", nullptr, 0x0A6B084Bu, "MAME a2pic",
          "634e91bae5938820da79183984c03aa06075cbd5701d480debcc4f6d70620001", 0u },
        // The Videx Videoterm: firmware and character sets, all four from
        // MAME's a2vidtrm romset (RetroBIOS has no loose copy).
        { "roms/videx_videoterm_v24_60hz.bin", "Videx Videoterm firmware v2.4 (60 Hz)", 2048,
          POM2_RETROBIOS_RAW "bios/Arcade/MAME/a2vidtrm.zip",
          "6.ic6.bin", nullptr, 0x5776FA24u, "MAME a2videoterm BIOS 0 (6.ic6.bin)",
          "420da3867e489824f5fc0377c287c48a125296f19e1306df764e8f63bd23b00a", 0u },
        { "roms/videx_videoterm_v24_50hz.bin", "Videx Videoterm firmware v2.4 (50 Hz)", 1024,
          POM2_RETROBIOS_RAW "bios/Arcade/MAME/a2vidtrm.zip",
          "videx videoterm rom 2.4.bin", nullptr, 0xBBE3BB28u,
          "MAME a2videoterm BIOS 1 (videx videoterm rom 2.4.bin)",
          "616f4d9f81a7a4ea0fa918842a05dfb3b503927776d2bfe97e6950b5431b562e", 0u },
        { "roms/videx_videoterm_char_normal.bin", "Videx Videoterm character ROM (normal)", 2048,
          POM2_RETROBIOS_RAW "bios/Arcade/MAME/a2vidtrm.zip",
          "videx videoterm character rom normal.bin", nullptr, 0x87F89F08u,
          "MAME a2videoterm (videx videoterm character rom normal.bin)",
          "ad873ca47e09def4c942177c84809d853231d4774e8d824e1b834d2033b8199c", 0u },
        { "roms/videx_videoterm_char_inverse.bin", "Videx Videoterm character ROM (inverse)", 2048,
          POM2_RETROBIOS_RAW "bios/Arcade/MAME/a2vidtrm.zip",
          "4.ic4.bin", nullptr, 0x8A497A48u, "MAME a2videoterm (4.ic4.bin)",
          "4d03bd0934ab39cb18f22444e0361f91d1984131759c07010398ad5cf84397c0", 0u },
        { "roms/ssc_341-0065-a.bin", "Super Serial Card EPROM (341-0065-A)", 2048,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2ssc.zip",
          "341-0065-a.bin", nullptr, 0xB7539D4Cu, "MAME a2ssc",
          "4fa1323ba31f4bd562486838397b7744257c126806766e360876720daca6e2aa", 0u },
        // The Slinky is ROM-gated (no ROM, empty slot) and RetroBIOS has it
        // only inside MAME's a2memexp romset.
        { "roms/slinky_341-0344a.bin", "Memory Expansion Card \"Slinky\" (341-0344A)", 4096,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2memexp.zip",
          "341-0344a.bin", nullptr, 0x1E994E17u, "MAME a2memexp",
          "2b9beab16f64cda027ef8f2a048e54f3cb8f8016eafdc98d7be500c6a90ccc9c", 0u },

        // The Applicard and the UltraTerm are ROM-gated; RetroBIOS has them
        // only inside MAME's romsets.
        { "roms/applicard_v9.bin", "PCPI Applicard Z80 boot ROM v9", 2048,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2aplcrd.zip",
          "applicard-v9.bin", nullptr, 0x1D461000u, "MAME a2aplcrd",
          "ee9841257e923e1d6be9cd366d2d98d12db9647c9cb1cfe3ce5d631f588cdeca", 0u },
        { "roms/videx_ultraterm_frm_b537.bin", "Videx UltraTerm firmware (original)", 4096,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2ulttrm.zip",
          "frm_b537.bin", nullptr, 0x1E85A93Eu, "MAME a2ulttrm",
          "8c9888dbc0c5dc8d51493e3f192a09415216ccb96d99e9d94ea29c58dec643e0", 0u },
        { "roms/videx_ultraterm_chs_7859.bin", "Videx UltraTerm character ROM (original)", 4096,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2ulttrm.zip",
          "chs_7859.bin", nullptr, 0xEBE8F333u, "MAME a2ulttrm",
          "d9c3108abb2a21a3807deb992af62c963891f18938f1da945e536f82e4676651", 0u },
        { "roms/videx_ultraterm_enh_frm_b5c9.bin", "Videx UltraTerm firmware (enhanced //e)", 4096,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2ultrme.zip",
          "frm_b5c9.bin", nullptr, 0xB71E05E0u, "MAME a2ultrme",
          "cb17d747d3370723df02504f94bcf72aae9ef6d7419dc1e2edeb2cccfedf4024", 0u },
        { "roms/videx_ultraterm_enh_chs_5604.bin", "Videx UltraTerm character ROM (enhanced //e)", 4096,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2ultrme.zip",
          "chs_5604.bin", nullptr, 0x3FB4E90Au, "MAME a2ultrme",
          "cbbfd3d07be729795d2b5a2bcdb1f1daf01af945f2f80430a5666bb7f0fedcd0", 0u },

        // ── The CCS 7710's PROMs and the DAN ][ EPROM ─────────────────
        // Both cards run POM2's own page without them. Until 2026-11-06
        // these three were ARCHIVE-ONLY (`url` = POM2's archive, no
        // fallback: romArchiveOnly), because RetroBIOS had no copy. Since
        // its PR #86 (merged 2026-11-05) it does: the 7710-03 pair inside
        // MAME's ccs7710 romset, the DAN ][ EPROM loose (ThorstenBr's
        // open-source Apple2Card, zlib). So they are ordinary entries now —
        // the archive first, RetroBIOS when it cannot supply them.
        { "roms/ccs7710_03h.u5", "CCS 7710 PROM 7710-03 (high, U5)", 256,
          POM2_RETROBIOS_RAW "bios/Arcade/MAME/ccs7710.zip",
          "7710-03h.u5", nullptr, 0xA2CDB6BDu, "MAME ccs7710 (7710-03h.u5)",
          "1e303244535c4f00f2c6758ab4c9416414e5228639921a5b1b3277ccea529bf3", 0u },
        { "roms/ccs7710_03l.u6", "CCS 7710 PROM 7710-03 (low, U6)", 256,
          POM2_RETROBIOS_RAW "bios/Arcade/MAME/ccs7710.zip",
          "7710-03l.u6", nullptr, 0x18E3983Fu, "MAME ccs7710 (7710-03l.u6)",
          "1af47c6f8c45af30483fd84bae77994583753a0268ca43c2c8f5b45fa4b4a04e", 0u },
        { "roms/dan2_eprom.bin", "DAN ][ Controller EPROM", 512,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/dan2_eprom.bin",
          nullptr, nullptr, 0xB1C3860Fu, "ThorstenBr DAN ][",
          "c64413319243ecab3e2a93a9f5e93702d372b32dd265fa13d45c38298a3a2130", 0u },
        { "roms/sc01a.bin", "Votrax SC-01A phoneme ROM", 512,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/votrax.zip",
          "sc01a.bin", nullptr, 0xFC416227u, "MAME votrax",
          "854f7d07fa0cd09afb06dc86216456f47e1a07bbd03810b4161dba2e49055dc4", 0u },
        // Import-only until 2026-12-17, archive-only until RetroBIOS's PR #90
        // (merged 2026-12-30) gave this one and the UniDisk's a second source
        // (its unidisk.zip holds three 4 KB dumps, another revision). Size, CRC and digest of the
        // SSI-263A ROM: Ssi263NativeVoice::kImage* (not included here: a
        // runtime header may not pull a card's).
        { "roms/ssi263a.bin", "SSI-263A speech chip parameter ROM", 2048,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/ssi263a.bin",
          nullptr, nullptr, 0xCC0A72EEu, "Appletini ONE ssi263a.bin",
          "9c3bba73319e1ed3652c85dac19874df04cbb72e62fdd63d6cbd7b34ff81f941", 0u },
        // The UniDisk 3.5's own ROM, and the SCSI card's, also
        // in RetroBIOS's a2scsi romset.
        { "roms/unidisk.bin", "UniDisk 3.5 drive processor (8 KB)", 8192,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/unidisk.bin",
          nullptr, nullptr, 0x819B265Du, "apple2.org.za UniDisk 3.5 ROM",
          "9f9f9160938f0b69c6f532f9acf194e3b48de8b195b6b47faad8423d6c1e3cce", 0u },
        { "roms/341-0437-a.bin", "Apple II SCSI Card Rev C (341-0437-A)", 16384,
          POM2_RETROBIOS_RAW "bios/Arcade/Arcade/a2scsi.zip",
          "341-0437-a.bin", nullptr, 0x5AFF85D3u, "MAME a2scsi",
          "5e1efe51b2c8be901ab4283c671bd84364a574845b7269f92bdddc4dae9ae5d5", 0u },

        // ── Reference dumps, and two a card runs: 341-0358-A (the Workstation
        //    Card), 341-0438-A (pom2_headless --superdrive-800) ─────────
        { "roms/341-0438-a.bin", "Apple 3.5\" SuperDrive controller", 32768,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/341-0438-a.bin",
          nullptr, nullptr, 0xC73FF25Bu, "MAME a2superdrive",
          "084587835c1d2c92f5708a9745fdd43ba32136fcdb861a12ee7d690de22dc172", 0u },
        { "roms/341-0358-A.bin", "Apple II Workstation Card firmware", 65536,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/341-0358-a.bin",
          nullptr, nullptr, 0x63819DCBu, "sha1 59c8e8c88bac5c31ada1306b412edfcf5912a720",
          "ce785b913b9fcec6db0fab89b2d94f07fcd07664a822531dcbba3a5ca70ca3bf", 0u },
        { "roms/342-0326-a.f12", "//e international keyboard decode ROM (FR)", 2048,
          POM2_RETROBIOS_RAW "bios/Apple/Apple%20II/342-0326-a.f12",
          nullptr, nullptr, 0xF04970A9u, "MAME apple2eefr",
          "4ae7ff693a486b155a70a8833047b3d4363464dace6760ed64bfb68db233ed4b", 0u },
    };
    return k;
}


bool dirIsWritable(const fs::path& dir)
{
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return false;
#if defined(_WIN32)
    // Asked every frame by a dialog that names the folder: one success is
    // kept, or a virus scanner holding the probe could send a single call, the
    // one that starts the download, to another folder.
    static std::mutex mutex;
    static std::set<fs::path> writable;
    const std::lock_guard<std::mutex> lock(mutex);
    if (writable.count(dir)) return true;
    const fs::path probe = dir / ".pom2_write_probe";
    {
        std::ofstream f(probe, std::ios::binary | std::ios::trunc);
        if (!f) return false;
    }
    fs::remove(probe, ec);
    writable.insert(dir);
    return true;
#else
    return ::access(pom2::utf8(dir).c_str(), W_OK) == 0;
#endif
}

bool readAll(const fs::path& path, std::vector<std::uint8_t>& out, std::string& err);

#ifndef __EMSCRIPTEN__
bool runHostTool(const std::string& exe,
                 const std::vector<std::string>& args,
                 const std::string& cwd,
                 int timeoutMs,
                 std::string& err,
                 const RomFetchCancel& cancelled = {})
{
#if !POM2_HAS_CHILD_PROCESS
    (void)exe; (void)args; (void)cwd; (void)timeoutMs; (void)cancelled;
    err = "helper programs are not available in this build";
    return false;
#else
    ChildProcess p;
    if (!p.start(exe, args, cwd, err)) return false;
    const auto t0 = std::chrono::steady_clock::now();
    while (p.isRunning()) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        if (elapsed > timeoutMs) {
            p.stop(500);
            err = exe + " timed out";
            return false;
        }
        // The 30 ms poll is also where a quit gets answered: without this the
        // panel's destructor waited out curl's full --max-time.
        if (cancelled && cancelled()) {
            p.stop(500);
            err = exe + " cancelled";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    if (p.lastExitCode() != 0) {
        err = exe + " exited " + std::to_string(p.lastExitCode());
        return false;
    }
    return true;
#endif
}

/// curl exit 23: this computer's fault, not the server's.
constexpr const char* kCannotWrite = "could not write the file (disk full, or a protected folder)";

bool downloadUrl(const std::string& url, const fs::path& dest, std::string& err,
                 const RomFetchCancel& cancelled = {})
{
    const std::string curl = ChildProcess::findOnPath("curl");
    if (curl.empty()) {
        err = "curl was not found on PATH — install it to fetch ROMs";
        return false;
    }
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    const fs::path tmp = pom2::fsPath(pom2::utf8(dest) + ".part");
    fs::remove(tmp, ec);
    // Our own cap as well as curl's: before curl 8.4 `--max-filesize` does
    // nothing when the server announces no size, and the 30 ms poll is where
    // it can be enforced (bug hunt 2026-11-07, as MediaSource's download).
    bool tooBig = false;
    auto oversized = [&] {
        std::error_code sec;
        const auto n = fs::file_size(tmp, sec);
        return !sec && n > kMaxUnpackedZipBytes;
    };
    const RomFetchCancel stop = [&] {
        if (oversized()) { tooBig = true; return true; }
        return cancelled && cancelled();
    };
    const bool ran = runHostTool(curl, curlDownloadArgs(url, pom2::utf8(tmp)), {}, 120000, err, stop);
    const bool big = tooBig || oversized();
    if (!ran || big) {
        fs::remove(tmp, ec);
        if (big) { err = "the file is larger than any ROM: " + url; return false; }
        // "/usr/bin/curl exited 56" told the user nothing. With `-f` an HTTP
        // status >= 400 is exit 22 — or 56 over HTTP/2: archive.org's dark
        // item answers 403, which curl 8 reports as "(56) … returned error".
        const auto at = err.rfind(" exited ");
        if (at != std::string::npos) {
            const int code = std::atoi(err.c_str() + at + 8);
            const char* why =
                code == 6  ? "the host name did not resolve" :
                code == 7  ? "the server could not be reached" :
                code == 23 ? kCannotWrite :
                code == 22 || code == 56 ? "the server refused the download (an HTTP error such as 403 or 404) or broke it off" :
                code == 28 ? "the download timed out" :
                code == 35 || code == 60 ? "the secure connection failed" :
                code == 63 ? "the file is larger than any ROM" : nullptr;
            if (why) err = std::string(why) + " (curl exit " + std::to_string(code) + "): " + url;
        }
        return false;
    }
    fs::rename(tmp, dest, ec);
    if (ec) {
        err = "could not publish download: " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

/// One member's bytes, read IN-PROCESS and only in-process (`ZipMember.h`:
/// stored and deflate, CRC and size checked, capped at
/// `kMaxUnpackedZipBytes` before a byte is inflated).
///
/// There used to be a host `unzip` / `tar` fallback for a member that
/// reader flags as unsupported — encrypted, or a method other than stored /
/// deflate. It is gone (bug hunt 2026-11-18 round 2): every archive POM2
/// fetches (its own on archive.org, the MAME romsets at the pinned
/// RetroBIOS commit) is stored or deflate, so the only thing that could
/// reach it was an archive that is not one of ours — and then a host tool
/// wrote its output with no size cap while it ran, and the `tar` branch
/// could not succeed anyway (it did not flatten the member's path, and GNU
/// tar does not read zip). Such a member is now a plain error; the SHA-256
/// gate would have refused its bytes in any case.
bool unpackZipMember(const fs::path& zip, const std::string& member,
                     std::vector<std::uint8_t>& bytes, std::string& err)
{
    std::vector<std::uint8_t> archive;
    if (!readAll(zip, archive, err)) return false;
    bool unsupported = false;
    if (readZipMember(archive, member, bytes, err, kMaxUnpackedZipBytes,
                      &unsupported))
        return true;
    if (unsupported)
        err = member + ": unsupported compression method (POM2 reads stored "
              "and deflate members only)";
    return false;
}
#endif

/// Largest thing this module will ever read into memory. The biggest catalog
/// entry is 64 KB (the Workstation Card) and the biggest zip a few hundred; the cap exists because
/// the file is whatever the network handed us.
constexpr std::size_t kMaxReadBytes = 64u * 1024u * 1024u;

bool readAll(const fs::path& path, std::vector<std::uint8_t>& out, std::string& err)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "could not read " + pom2::utf8(path);
        return false;
    }
    f.seekg(0, std::ios::end);
    // `tellg()` returns -1 on a stream that cannot seek (a fifo left behind
    // where the download should be) and the old cast turned that into
    // SIZE_MAX: `out.resize(SIZE_MAX)` throws length_error/bad_alloc, and the
    // throw escaped through the fetch thread — leaving `fetchRunning_` stuck
    // true, so the panel's Download button stayed disabled for the rest of
    // the session with no message anywhere.
    const std::streampos end = f.tellg();
    if (end < 0) {
        err = "could not measure " + pom2::utf8(path);
        return false;
    }
    const auto n = static_cast<std::uintmax_t>(end);
    if (n > kMaxReadBytes) {
        err = pom2::utf8(path.filename()) + " is " + std::to_string(n) +
              " bytes — refusing to load it";
        return false;
    }
    f.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(n));
    if (n && !f.read(reinterpret_cast<char*>(out.data()),
                     static_cast<std::streamsize>(n))) {
        err = "short read of " + pom2::utf8(path);
        return false;
    }
    return true;
}

/// CRC-32 (IEEE, reflected) — the same law RomStatus_ImGui displays, so the
/// panel's verdict and this gate cannot disagree.
std::uint32_t crc32Bytes(const std::vector<std::uint8_t>& bytes)
{
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::uint8_t b : bytes) c = table[(c ^ b) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/// Install `bytes` as `dest`, but only if they are the dump we asked for.
///
/// Size was the only gate. The catalogue carries a CRC32 for the entries POM2
/// has a documented reference for, and it was displayed in the ROM Status
/// panel and used for nothing else — so a download that was the right LENGTH
/// and the wrong FILE (a mirror serving another revision, an error page
/// padded out) landed in the user's roms/ and surfaced days later as "it
/// doesn't boot". Verify before publishing, refuse on mismatch, and say what
/// was expected. (Bug hunt 2026-09-06 #H9.)
/// Where a replaced dump goes. OUTSIDE roms/ on purpose: the packaging
/// manifest ships that directory's working tree as-is, and a user's old ROM
/// has no business in a release package.
}  // namespace
std::filesystem::path replacedRomsDir()
{
    return userDataDir() / "roms-replaced";
}
namespace {

/// Copy `dest` aside before it is replaced. The planner re-verifies present
/// files and replaces the ones that are not the dump the catalogue names —
/// which is right for a damaged dump and wrong for a legitimate VARIANT the
/// catalogue has no digest for (a 16 KB //e firmware, another //c revision,
/// an older EPROM). POM2 cannot tell those apart, so it never destroys
/// either: the old file is kept, and the replacement does not happen at all
/// if it cannot be (bug hunt 2026-09-16).
bool backupBeforeReplace(const fs::path& dest, std::string& backupOut, std::string& err)
{
    backupOut.clear();
    std::error_code ec;
    if (!fs::exists(dest, ec)) return true;          // nothing to keep
    const fs::path dir = replacedRomsDir();
    fs::create_directories(dir, ec);
    if (ec) {
        err = "cannot keep the old " + pom2::utf8(dest.filename()) +
              " (" + pom2::utf8(dir) + ": " + ec.message() + ") — not replaced";
        return false;
    }
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tmv);
    for (int n = 0; n < 100; ++n) {
        const fs::path target = dir / pom2::fsPath(pom2::utf8(dest.filename()) + "." + stamp +
            (n ? ("-" + std::to_string(n)) : std::string()));
        ec.clear();
        // copy_options::none refuses an existing target: never overwrite a
        // backup either.
        if (fs::copy_file(dest, target, fs::copy_options::none, ec)) {
            backupOut = pom2::utf8(target);
            return true;
        }
        if (!fs::exists(target)) break;              // a real failure
    }
    err = "cannot keep the old " + pom2::utf8(dest.filename()) +
          (ec ? (": " + ec.message()) : std::string()) + " — not replaced";
    return false;
}

bool commitBytes(const fs::path& dest, const RomFetchEntry& entry,
                 const std::vector<std::uint8_t>& bytes, std::string& err,
                 std::string& backupOut)
{
    if (entry.expectedSize && bytes.size() != entry.expectedSize) {
        err = pom2::utf8(dest.filename()) + " is " + std::to_string(bytes.size()) +
              " bytes, expected " + std::to_string(entry.expectedSize);
        return false;
    }
    if (entry.expectedCrc) {
        const std::uint32_t got = crc32Bytes(bytes);
        if (got != entry.expectedCrc) {
            char buf[192];
            std::snprintf(buf, sizeof(buf),
                          "%s has CRC32 %08X, expected %08X%s%s",
                          pom2::utf8(dest.filename()).c_str(), got,
                          entry.expectedCrc,
                          entry.crcLabel ? " — " : "",
                          entry.crcLabel ? entry.crcLabel : "");
            err = buf;
            return false;
        }
    }
    // CRC32 detects damage; it does not identify a file. A 32-bit
    // non-cryptographic checksum is trivially collidable ON PURPOSE, so
    // "right size, right CRC" is not evidence that these are the bytes POM2
    // vouches for — and this file is about to be installed as the machine's
    // firmware. SHA-256 is, wherever the catalogue has one.
    if (entry.expectedSha256 && *entry.expectedSha256) {
        const std::string got = sha256Hex(bytes.data(), bytes.size());
        if (got != entry.expectedSha256) {
            err = pom2::utf8(dest.filename()) + " has SHA-256 " + got +
                  ", expected " + entry.expectedSha256 +
                  " — this is not the dump POM2 asked for";
            return false;
        }
    }
    // Already exactly these bytes (another POM2 got there first, or the file
    // was fine all along): nothing to replace, nothing to keep.
    {
        std::error_code xec;
        std::vector<std::uint8_t> have;
        std::string readErr;
        if (fs::exists(dest, xec) && readAll(dest, have, readErr) && have == bytes) {
            backupOut.clear();
            return true;
        }
    }
    // Only now, with the download proven to be the right file: keep what it
    // is about to replace.
    if (!backupBeforeReplace(dest, backupOut, err)) return false;
    std::error_code ec;
    fs::create_directories(dest.parent_path(), ec);
    if (!writeFileAtomic(dest, bytes.data(), bytes.size(), ec)) {
        err = "could not write " + pom2::utf8(dest) +
              (ec ? (": " + ec.message()) : std::string());
        return false;
    }
    return true;
}

std::string defaultPresent(const char* destRel)
{
    return findResource(destRel);
}

}  // namespace

const std::vector<RomFetchEntry>& romFetchCatalog()
{
    return catalogStorage();
}

std::vector<std::string> curlDownloadArgs(const std::string& url,
                                          const std::string& outPath)
{
    // `-fsSL` alone was the whole policy, and it followed a redirect from
    // https:// to http:// without a word — a downgrade any network position
    // can force, after which the "verified" bytes are whatever the wire says.
    // `--proto` pins the FIRST request to HTTPS, `--proto-redir` pins every
    // hop after it, and `--max-filesize` stops a mirror answering a 256-byte
    // PROM with a terabyte: the old 64 MB cap was applied when READING the
    // file back, i.e. after it had already landed on the user's disk.
    return { "-fsSLg",          // -g: brackets are URL text, not a curl glob
             "--proto",       "=https",
             "--proto-redir", "=https",
             "--max-filesize", std::to_string(kMaxUnpackedZipBytes),
             "--connect-timeout", "15",   // a black-holed host fails fast
             "--retry", "2", "--max-time", "90",
             "-o", outPath, url };
}

bool zipUnpackedSizeWithinCap(const std::vector<std::uint8_t>& zip,
                              std::uintmax_t& totalOut,
                              std::string& err)
{
    totalOut = 0;
    // Walk the central directory, which is the only place a zip states the
    // uncompressed size of every member up front. Find the End Of Central
    // Directory record by scanning back from the tail (the comment field is
    // variable-length, so there is no fixed offset).
    if (zip.size() < 22) { err = "archive is too small to be a zip"; return false; }
    const std::size_t maxBack = std::min<std::size_t>(zip.size(), 22u + 65535u);
    std::size_t eocd = 0;
    bool found = false;
    for (std::size_t back = 22; back <= maxBack; ++back) {
        const std::size_t off = zip.size() - back;
        const std::size_t commentLength = static_cast<std::size_t>(zip[off + 20]) |
                                         (static_cast<std::size_t>(zip[off + 21]) << 8);
        // Comments may contain the same signature: only a record whose
        // declared comment reaches EOF can describe this archive.
        if (zip[off] == 0x50 && zip[off+1] == 0x4B &&
            zip[off+2] == 0x05 && zip[off+3] == 0x06 &&
            commentLength == back - 22) { eocd = off; found = true; break; }
    }
    if (!found) { err = "no zip central directory (not an archive?)"; return false; }

    auto le16 = [&](std::size_t o) {
        return static_cast<std::uint32_t>(zip[o]) |
              (static_cast<std::uint32_t>(zip[o+1]) << 8);
    };
    auto le32 = [&](std::size_t o) {
        return  static_cast<std::uint32_t>(zip[o])        |
               (static_cast<std::uint32_t>(zip[o+1]) << 8) |
               (static_cast<std::uint32_t>(zip[o+2]) << 16)|
               (static_cast<std::uint32_t>(zip[o+3]) << 24);
    };
    const std::uint32_t count = le16(eocd + 10);
    std::size_t         cd    = le32(eocd + 16);
    for (std::uint32_t i = 0; i < count; ++i) {
        // By subtraction: on wasm32 `cd + 46` wraps for a hostile uint32
        // offset and the read lands before the buffer (bug hunt 2026-11-17).
        if (cd > zip.size() || zip.size() - cd < 46 ||
            !(zip[cd] == 0x50 && zip[cd+1] == 0x4B &&
              zip[cd+2] == 0x01 && zip[cd+3] == 0x02)) {
            err = "malformed zip central directory";
            return false;
        }
        totalOut += le32(cd + 24);                       // uncompressed size
        if (totalOut > kMaxUnpackedZipBytes) {
            err = "archive expands to more than " +
                  std::to_string(kMaxUnpackedZipBytes) +
                  " bytes — refusing to unpack it";
            return false;
        }
        cd += 46 + le16(cd + 28) + le16(cd + 30) + le16(cd + 32);
    }
    return true;
}

// Where an install of `destRel` must go: `destRoot`, unless a wrong dump of
// the same name sits in a root searched BEFORE it — that file would keep
// winning findResource, the dump would be saved where the machine never
// looks, and the run reported "saved 0, failed 1" for ever (seen 2026-11-25:
// a stale apple2p.rom in the user data directory, the download going to the
// work tree's roms/). When that root takes downloads the dump is replaced THERE
// (the previous file kept as a backup). One rule for the download and the
// import: the import used to write to destRoot and then report "refused".
std::filesystem::path romInstallTarget(const char* destRel, const std::filesystem::path& destRoot)
{
    namespace fs = std::filesystem;
    const fs::path dest = destRoot / pom2::fsPath(destRel).filename();
    const std::string shadow = findResource(destRel);
    if (shadow.empty()) return dest;
    std::error_code ec;
    const auto canonical = [&ec](const fs::path& p) {
        const fs::path c = fs::weakly_canonical(fs::absolute(p, ec), ec);
        return ec ? p : c;
    };
    const fs::path ours = canonical(destRoot), theirs = canonical(pom2::fsPath(shadow).parent_path());
    // BEFORE, in the search order: a file found after `destRoot` loses to the
    // new dump by itself, and may be another program's. Until 2027-01-01 it
    // was replaced there, and `destRoot` got nothing.
    for (const auto& base : resourceSearchDirs()) {
        const fs::path roms = canonical(base.empty() ? fs::path("roms") : base / "roms");
        if (roms == ours) return dest;
        if (roms == theirs) break;
    }
    return romsDirTakesDownloads(pom2::fsPath(shadow).parent_path()) ? pom2::fsPath(shadow) : dest;
}

bool romsDirTakesDownloads(const std::filesystem::path& romsDir)
{
    // Never inside a macOS bundle, writable or not. A notarized .app is
    // sealed: a file added under Contents/ breaks its code signature and
    // Gatekeeper calls the app damaged. And replacing the .app with a new
    // version — how a Mac app is updated — would throw the downloaded
    // ROMs away with the old bundle. ~/Library/Application Support/POM2
    // survives both.
    for (const auto& part : romsDir) {
        const std::string s = pom2::utf8(part);
        if (s.size() > 4 && s.compare(s.size() - 4, 4, ".app") == 0) return false;
    }
    // Nor in a folder Scoop installed: each version gets its own and an
    // uninstall deletes it, ROMs included (seen on a Windows runner,
    // 2026-12-31). Scoop leaves its manifest beside the program; the name
    // was install.json before it was scoop-install.json.
    std::error_code ec;
    const fs::path package = fs::absolute(romsDir, ec).lexically_normal().parent_path();
    if (fs::exists(package / "scoop-install.json", ec) ||
        (fs::exists(package / "install.json", ec) && fs::exists(package / "manifest.json", ec)))
        return false;
    return dirIsWritable(romsDir);
}

std::filesystem::path writableRomsDir()
{
    // POM2's own roms/ first: the folder its firmware is loaded from — beside
    // the binary in a portable package, ./roms in a source checkout — so a
    // download lands next to the dumps it completes. The per-user data dir
    // is never that folder: it is the override root, searched first. Created
    // by nothing here: this also feeds a tooltip, and hovering it used to
    // create the directory.
    const fs::path perUser = userDataDir();
    std::error_code ec;
    for (const auto& base : resourceSearchDirs()) {
        if (!base.empty() && fs::equivalent(base, perUser, ec)) continue;
        // The empty root is the working directory, and it is a root like the
        // others (it used to be skipped, so a writable ./roms was never used).
        const fs::path roms = base.empty() ? fs::path("roms") : base / "roms";
        if (!fs::is_directory(roms, ec)) continue;
        // The first roms/ found is the one the machine loads from. If it
        // cannot take files — an AppImage, /usr/share, a macOS .app, Scoop — the
        // per-user folder can, and it is searched first, so what lands there
        // is still what the machine loads.
        if (!romsDirTakesDownloads(roms)) break;
        const fs::path abs = fs::absolute(roms, ec);
        return ec ? roms : abs.lexically_normal();
    }
    return perUser / "roms";
}

std::string displayPath(const std::filesystem::path& p)
{
    std::string s = pom2::utf8(p);
#if defined(_WIN32)
    const std::filesystem::path home = pom2::envPath("USERPROFILE");
#else
    const std::filesystem::path home = pom2::envPath("HOME");
#endif
    if (!home.empty()) {
        const std::string h = pom2::utf8(home.lexically_normal());
        if (s.size() > h.size() && s.compare(0, h.size(), h) == 0 &&
            (s[h.size()] == '/' || s[h.size()] == '\\'))
            return "~" + s.substr(h.size());
    }
    return s;
}

bool romDownloadable(const RomFetchEntry& e)
{
    return e.url && *e.url;
}

bool romImportOnly(const char* destRel)
{
    if (!destRel) return false;
    bool listed = false;
    for (const auto& e : catalogStorage()) {
        if (!e.destRel || std::strcmp(e.destRel, destRel) != 0) continue;
        if (romDownloadable(e)) return false;
        listed = true;
    }
    return listed;
}

bool romArchiveOnly(const RomFetchEntry& e)
{
    return e.url && std::strcmp(e.url, kPom2RomArchiveUrl) == 0;
}

std::vector<const RomFetchEntry*> romsToFetch(
    const std::function<bool(const char* destRel)>& present)
{
    std::vector<const RomFetchEntry*> out;
    for (const auto& e : catalogStorage()) {
        if (romDownloadable(e) && !present(e.destRel)) out.push_back(&e);
    }
    return out;
}

std::vector<const RomFetchEntry*> romsToFetch()
{
    std::vector<const RomFetchEntry*> out;
    for (const auto& e : catalogStorage()) {
        if (!romDownloadable(e)) continue;     // import-only: nothing to fetch
        const std::string resolved = defaultPresent(e.destRel);
        if (resolved.empty()) { out.push_back(&e); continue; }
        // Present is not the same as CORRECT. The ROM Status panel already
        // paints a wrong-size / wrong-digest dump red, but "Download missing"
        // used a bare findResource() probe and reported "everything is
        // already present" — so the one button that could replace the bad
        // file refused to run. Re-verify with the same gate commitBytes
        // applies to a fresh download; an entry with no reference digest and
        // no expected size stays "present" on the strength of its existence,
        // which is all POM2 knows about it.
        std::vector<std::uint8_t> have;
        std::string err;
        if (!readAll(pom2::fsPath(resolved), have, err) || !localDumpAcceptable(e, have))
            out.push_back(&e);
    }
    return out;
}

bool installFetchedRom(const fs::path& dest, const RomFetchEntry& entry,
                       const std::vector<std::uint8_t>& bytes,
                       std::string& err, std::string& backupOut)
{
    return commitBytes(dest, entry, bytes, err, backupOut);
}

bool localDumpAcceptable(const RomFetchEntry& e, const std::vector<std::uint8_t>& have)
{
    // The alternate size is a DIFFERENT dump that is legitimate too — the
    // 12 KB six-chip II+ image beside the 20 KB one the catalogue fetches.
    // The digests below describe the fetched dump, so they cannot apply to
    // it: checking them anyway flagged every 12 KB II+ tree as broken and
    // "Download missing" replaced a firmware that boots (bug hunt 2026-09-16,
    // the same regression bug hunt #10 had fixed, re-opened when the II+
    // entry gained a SHA-256).
    if (e.altPresentSize && have.size() == e.altPresentSize &&
        have.size() != e.expectedSize)
        return true;
    if (e.expectedSize && have.size() != e.expectedSize) return false;
    if (e.expectedSha256 && *e.expectedSha256 &&
        sha256Hex(have.data(), have.size()) != e.expectedSha256)
        return false;
    if (e.expectedCrc && crc32Bytes(have) != e.expectedCrc) return false;
    return true;
}

namespace {

#ifndef __EMSCRIPTEN__
constexpr const char* kFetchDirPrefix = ".retrobios-fetch";

fs::path uniqueFetchDir(const fs::path& destRoot)
{
    static std::atomic<unsigned long long> counter{0};
#ifdef _WIN32
    const unsigned long pid = static_cast<unsigned long>(::_getpid());
#else
    const unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
    return destRoot / pom2::fsPath(std::string(kFetchDirPrefix) + "-" + std::to_string(pid) +
                       "-" + std::to_string(counter.fetch_add(1) + 1));
}

void sweepStaleFetchDirs(const fs::path& destRoot)
{
    std::error_code ec;
    const auto cutoff = fs::file_time_type::clock::now() - std::chrono::hours(24);
    for (fs::directory_iterator it(destRoot, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = pom2::utf8(it->path().filename());
        if (name.rfind(kFetchDirPrefix, 0) != 0) continue;
        std::error_code sec;
        if (!it->is_directory(sec) || sec) continue;
        const auto mtime = fs::last_write_time(it->path(), sec);
        if (sec || mtime > cutoff) continue;
        fs::remove_all(it->path(), sec);
    }
}

#endif

}  // namespace

std::string romArchiveMember(const RomFetchEntry& e)
{
    return "roms/" + pom2::utf8(pom2::fsPath(e.destRel).filename());
}

RomFetchResult fetchMissingRoms(const fs::path& destRoot,
                                const RomFetchProgress& progress,
                                const RomFetchCancel& cancelled,
                                RomFetchSources sources)
{
    RomFetchResult r;

#if defined(__EMSCRIPTEN__)
    (void)destRoot;
    (void)progress;
    (void)cancelled;
    (void)sources;
    r.error   = "ROM download is not available in the browser build";
    r.summary = r.error;
    return r;
#else
    if (!sources.download && ChildProcess::findOnPath("curl").empty()) {
        r.error   = "curl was not found on PATH — install it to fetch ROMs";
        r.summary = r.error;
        return r;
    }
    // curl, unless a test plays the servers (RomFetchSources::download).
    auto fetchUrl = [&](const std::string& url, const fs::path& dest, std::string& err) {
        if (!sources.download) return downloadUrl(url, dest, err, cancelled);
        std::error_code dec;
        fs::create_directories(dest.parent_path(), dec);
        return sources.download(url, dest, err);
    };

    auto missing = romsToFetch();
    // The default machine first: a run cut short then starts that one, not
    // the ][+ the catalogue lists before it.
    std::stable_partition(missing.begin(), missing.end(), [](const RomFetchEntry* e) {
        return std::strcmp(e->destRel, "roms/apple2e.rom") == 0 ||
               std::strcmp(e->destRel, "roms/apple2e_char.rom") == 0;
    });
    int downloadable = 0;
    for (const auto& e : catalogStorage()) downloadable += romDownloadable(e) ? 1 : 0;
    r.skipped = downloadable - static_cast<int>(missing.size());
    if (missing.empty()) {
        r.summary = "Every ROM POM2 can download is already present.";
        return r;
    }

    std::error_code ec;
    fs::create_directories(destRoot, ec);
    if (!fs::is_directory(destRoot, ec)) {
        r.error   = "cannot create " + pom2::utf8(destRoot);
        r.summary = r.error;
        return r;
    }

    // One scratch directory PER RUN. The name used to be fixed, and every run
    // removed it at start and at end — so a second POM2 on the same $HOME
    // pressing Download deleted the first one's half-written files from under
    // its curl (bug hunt 2026-09-16). Leftovers of a crashed run are swept by
    // age instead: a live fetch is minutes old, a day-old one is debris.
    sweepStaleFetchDirs(destRoot);
    const fs::path scratch = uniqueFetchDir(destRoot);
    fs::create_directories(scratch, ec);
    if (!fs::is_directory(scratch, ec)) {
        r.error   = "cannot write to " + displayPath(destRoot);
        r.summary = r.error + ".";
        return r;
    }
    const auto stopped = [&] { return cancelled && cancelled(); };

    std::unordered_map<std::string, fs::path> zipCache;
    // A romset that failed is not asked for again in this run: each of its
    // members used to re-download it, every attempt up to the full timeout.
    std::unordered_map<std::string, std::string> zipFailed;
    const int total = static_cast<int>(missing.size());
    int done = 0;

    auto tick = [&](const char* label) {
        if (progress) progress(done, total, label);
    };

    // One archive, downloaded once per run. Zip-bomb gate BEFORE anything is
    // unpacked: a few hundred downloaded kilobytes can expand to gigabytes,
    // and the 64 MB cap this module had was applied when reading the
    // EXTRACTED member back — long after the disk was full. The central
    // directory states every member's uncompressed size up front, so the
    // check costs one read of the archive just fetched.
    auto fetchZip = [&](const std::string& url, std::string& err) -> fs::path {
        auto it = zipCache.find(url);
        if (it != zipCache.end()) return it->second;
        if (auto bad = zipFailed.find(url); bad != zipFailed.end()) {
            err = bad->second;
            return {};
        }
        fs::path zipPath = scratch / pom2::fsPath("pack-" + std::to_string(zipCache.size() + zipFailed.size()) + ".zip");
        if (!fetchUrl(url, zipPath, err)) {
            if (!(cancelled && cancelled())) zipFailed.emplace(url, err);
            return {};
        }
        std::vector<std::uint8_t> zipBytes;
        std::uintmax_t unpacked = 0;
        if (!readAll(zipPath, zipBytes, err) ||
            !zipUnpackedSizeWithinCap(zipBytes, unpacked, err)) {
            std::error_code rmEc;
            fs::remove(zipPath, rmEc);
            zipFailed.emplace(url, err);
            return {};
        }
        zipCache.emplace(url, zipPath);
        return zipPath;
    };

    // The primary source: POM2's own archive, every dump under the name POM2
    // probes. Fetched once; a failure here only means every entry goes to
    // RetroBIOS, as it did before the archive existed.
    fs::path archiveZip;
    std::string archiveDown;   // why the primary source was not used, for the summary
    if (sources.archive) {
        tick("POM2 ROM archive (archive.org)");
        std::string err;
        archiveZip = fetchZip(kPom2RomArchiveUrl, err);
        if (archiveZip.empty() && err.rfind(kCannotWrite, 0) == 0) {
            fs::remove_all(scratch, ec);
            r.error   = err;
            r.summary = "Nothing saved to " + displayPath(destRoot) + ": " + kCannotWrite + ".";
            return r;
        }
        if (archiveZip.empty() && !stopped()) {
            // A page served in place of the zip (HTTP 200 + HTML) fails the
            // central-directory read in fetchZip and is deleted there; the
            // scratch dir goes at the end of the run, so nothing is reused.
            archiveDown = "POM2's ROM archive on archive.org is unavailable (" + err + ")";
            log().warn("ROM", archiveDown + " — falling back to RetroBIOS");
        }
    }

    bool abandoned = false;
    // RetroBIOS unreachable twice in a row: the rest would each wait out the
    // same timeouts, forty minutes in all on a network that drops packets.
    int unreachable = 0;
    std::string unreachableWhy;
    for (const RomFetchEntry* e : missing) {
        if (stopped()) { abandoned = true; break; }
        tick(e->label);
        std::string err;
        std::string backup;
        const fs::path dest = romInstallTarget(e->destRel, destRoot);

        bool ok = false;
        const char* from = "the POM2 archive";
        // An archive-only entry has no second source: with the archive down
        // its error is the archive's, and RetroBIOS is not asked for it.
        const bool archiveOnly = romArchiveOnly(*e);
        // The archive's own sentence closes the summary; the entry's error
        // names the dump (it was the archive's sentence, said twice).
        if (archiveZip.empty() && archiveOnly)
            err = std::string(e->destRel) + ": only POM2's ROM archive has it" +
                  (sources.archive ? "." : ", and it was not asked.");
        if (!archiveZip.empty()) {
            // Same gates as a RetroBIOS download: a member that is absent, or
            // is not the dump the catalogue names, is fetched from RetroBIOS.
            std::vector<std::uint8_t> bytes;
            ok = unpackZipMember(archiveZip, romArchiveMember(*e), bytes, err) &&
                 commitBytes(dest, *e, bytes, err, backup);
            if (!ok)
                log().warn("ROM", std::string("POM2 archive: ") + e->destRel +
                           ": " + err + " — trying RetroBIOS");
        }
        if (!ok && unreachable >= 2 && !archiveOnly) {
            err = unreachableWhy;
        } else if (!ok && sources.retroBios && !archiveOnly) {
            from = "RetroBIOS";
            err.clear();
            backup.clear();
            if (!e->zipMember) {
                const fs::path raw = scratch / pom2::fsPath(e->destRel).filename();
                ok = fetchUrl(e->url, raw, err);
                if (ok) {
                    std::vector<std::uint8_t> bytes;
                    ok = readAll(raw, bytes, err) &&
                         commitBytes(dest, *e, bytes, err, backup);
                }
            } else {
                const fs::path zipPath = fetchZip(e->url, err);
                if (!zipPath.empty()) {
                    std::vector<std::uint8_t> bytes;
                    ok = unpackZipMember(zipPath, e->zipMember, bytes, err);
                    if (ok && e->zipConcat) {
                        for (const char* const* m = e->zipConcat; *m; ++m) {
                            std::vector<std::uint8_t> more;
                            if (!unpackZipMember(zipPath, *m, more, err)) {
                                ok = false;
                                break;
                            }
                            bytes.insert(bytes.end(), more.begin(), more.end());
                        }
                    }
                    if (ok)
                        ok = commitBytes(dest, *e, bytes, err, backup);
                }
            }
            const bool noAnswer = !ok && (err.find("(curl exit 6)") != std::string::npos ||
                                          err.find("(curl exit 7)") != std::string::npos ||
                                          err.find("(curl exit 28)") != std::string::npos);
            unreachable = noAnswer ? unreachable + 1 : 0;
            if (noAnswer) unreachableWhy = err;
        }
        if (!ok && stopped()) { abandoned = true; break; }   // cut short, not failed

        if (!ok && err.empty()) err = "no source could supply it";
        if (ok) {
            // Saved is not USED: a root searched before `destRoot` that holds
            // this name (and could not be the destination — not writable)
            // still wins findResource, and it holds the wrong dump, or this
            // entry would not have been fetched. Say so instead of reporting
            // a success the machine will not see.
            const std::string resolved = findResource(e->destRel);
            std::error_code eqEc;
            if (!resolved.empty() && !fs::equivalent(pom2::fsPath(resolved), dest, eqEc)) {
                ok = false;
                err = std::string("saved ") + pom2::utf8(dest) + ", but " +
                      resolved + " is found first and is not the expected "
                      "dump — remove or replace it";
            }
        }
        if (ok) {
            ++r.saved;
            if (from[0] == 'R') ++r.fromRetroBios; else ++r.fromArchive;
            log().info("ROM", std::string("fetched ") + e->destRel + " from " + from);
            if (!backup.empty()) {
                ++r.replaced;
                log().info("ROM", std::string("the previous ") +
                           pom2::utf8(pom2::fsPath(e->destRel).filename()) +
                           " was not the expected dump; kept as " + backup);
            }
        } else {
            ++r.failed;
            log().warn("ROM", std::string("fetch of ") + e->destRel +
                       " failed: " + err);
            if (r.error.empty()) r.error = err;
        }
        ++done;
        tick(e->label);
    }

    fs::remove_all(scratch, ec);
    if (abandoned) {
        r.error   = "cancelled";
        r.summary = "Cancelled: saved " + std::to_string(r.saved) + (r.saved == 1 ? " ROM" : " ROMs") +
                    " to " + displayPath(destRoot) + ". Download missing ROMs fetches the rest.";
        return r;
    }

    // Strings, not a fixed buffer: a 192-byte one cut the first error in
    // its URL, dropping the dump's name — the part that says which file
    // failed — and could cut a UTF-8 path mid-character (bug hunt 2026-12-08).
    std::string head;
    if (r.failed == 0) {
        head = "Saved " + std::to_string(r.saved) + (r.saved == 1 ? " ROM" : " ROMs") +
               " to " + displayPath(destRoot) + " (" + std::to_string(r.skipped) +
               " already present" +
               (r.fromRetroBios ? ", " + std::to_string(r.fromRetroBios) + " from RetroBIOS"
                                : std::string()) + ").";
        if (r.replaced > 0) {
            // Say it where the user is looking: a file they had is not the
            // one in roms/ any more.
            r.summary = " " + std::to_string(r.replaced) +
                        " replaced a different file, kept in " +
                        displayPath(replacedRomsDir()) + ".";
        }
    } else {
        head = "Saved " + std::to_string(r.saved) + ", failed " + std::to_string(r.failed) +
               ", skipped " + std::to_string(r.skipped) + " — " + r.error;
    }
    r.summary = head + r.summary;
    // Name the primary source when it was down: the panel otherwise reads
    // as if RetroBIOS alone were the plan, or blames an entry's error.
    if (!archiveDown.empty())
        r.summary += " " + archiveDown + (sources.retroBios ? "; RetroBIOS was used instead." : ".");
    return r;
#endif
}

}  // namespace pom2
