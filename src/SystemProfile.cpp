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

#include "SystemProfile.h"

#include "CpuClock.h"

namespace pom2 {

namespace {

// No ROM ships in the repo or in a desktop package (see
// packaging/bundle.manifest); a user can still override any dump in the
// per-user data dir. Each profile's probe list
// supports a few historical filenames so a user who downloaded a
// "system_rom_pack" from anywhere reasonable still gets a match. The
// candidate order is: machine-specific first (apple2o = original,
// apple2p = plus, apple2e, apple2c-32K/16K), then the generic
// `apple2.rom` fallback for legacy POM2 installs.

const ProfileConfig& cfgAppleII()
{
    static const ProfileConfig cfg{
        SystemProfile::AppleII,
        "ii",
        "Apple ][ Original (1977)",
        { "roms/apple2o.rom", "roms/apple2.rom" },
        { "roms/apple2_char.rom" },
        /*iieMode=*/false,
        M6502::CpuMode::NMOS,
        POM2_TIMING_NTSC.cyclesPerFrame,
        {},   // builtInSlots: all 7 slots free (real Apple ][ exposed 8 physical slots)
    };
    return cfg;
}

const ProfileConfig& cfgAppleIIPlus()
{
    static const ProfileConfig cfg{
        SystemProfile::AppleIIPlus,
        "ii+",
        "Apple ][+ (1979)",
        { "roms/apple2p.rom", "roms/apple2.rom" },
        { "roms/apple2_char.rom" },
        /*iieMode=*/false,
        M6502::CpuMode::NMOS,
        POM2_TIMING_NTSC.cyclesPerFrame,
        {},   // all slots free
    };
    return cfg;
}

const ProfileConfig& cfgAppleIIeUnenhanced()
{
    static const ProfileConfig cfg{
        SystemProfile::AppleIIeUnenhanced,
        "iie-u",
        // Named to mirror its Enhanced sibling ("Apple //e Enhanced
        // (1985)") so the menu reads as a matched pair.
        "Apple //e Unenhanced (1983)",
        // Apple parts 342-0135-B ($C000-$DFFF: the internal $C100-$CFFF
        // firmware + $D000-$DFFF) + 342-0134-A ($E000-$FFFF) = 16 KB
        // original //e firmware. [D] MAME apple2e.cpp:5607-5609 @ mame0289
        // (`ROM_START(apple2e)`). Fall back to the
        // generic apple2e.rom only if the dedicated dump is absent — but
        // beware: that fallback is most likely the Enhanced firmware, so
        // switchProfile logs that the ROM identity may not match (a file-name check, ProfileSwitch.cpp).
        { "roms/apple2e_unenh.rom", "roms/342-0135-b.64.rom",
          "roms/apple2e.rom" },
        // 1983 //e shipped the char ROM WITHOUT MouseText (the dump is 4 KB,
        // whatever `_2k` in its file name suggests). The
        // Enhanced char ROM is rejected for fidelity — the mousetext
        // glyphs at $40-$5F when ALTCHAR=on would be wrong on Unenhanced.
        // [D] MAME apple2e.cpp:5604 @ mame0289 — ROM_START(apple2e) loads
        //     "342-0133-a.chr"; "341-0265-a.chr" (:5808) is the //c's, the
        //     same bytes as the Enhanced //e's 342-0265-A (CRC 2651014d).
        // The second probe here was `341-0265-a.chr.rom` until 2026-11-05:
        // the MouseText ROM this very comment rejects, reachable whenever
        // the first file was missing and a MAME-named //c set was not.
        // With neither, loadProfileCharRom rebuilds it from the Enhanced one
        // before it settles for the ][+'s.
        { "roms/apple2e_char_2k.rom", "roms/342-0133-a.chr.rom",
          "roms/apple2_char.rom" },
        /*iieMode=*/true,
        // Unenhanced //e = NMOS 6502 (no STZ/BRA/PHX/PLX, no decimal-mode
        // fix). Software that uses CMOS opcodes will trap to NOP/KIL.
        M6502::CpuMode::NMOS,
        POM2_TIMING_NTSC.cyclesPerFrame,
        {},   // all 7 slots free (//e has real expansion slots)
    };
    return cfg;
}

const ProfileConfig& cfgAppleIIe()
{
    static const ProfileConfig cfg{
        SystemProfile::AppleIIe,
        "iie",
        "Apple //e Enhanced (1985)",
        { "roms/apple2e.rom" },
        // Apple //e Enhanced char ROM (4 KB) carries mousetext + lowercase;
        // fall back to the 2 KB II/II+ ROM if the user only has the older
        // dump (POM2's `loadCharRom` normalises both to AppleWin csbits).
        { "roms/apple2e_char.rom", "roms/apple2_char.rom" },
        /*iieMode=*/true,
        // Enhanced //e ships a 65C02. The non-enhanced //e (1983) uses
        // the AppleIIeUnenhanced profile (NMOS 6502, 2 KB char ROM).
        M6502::CpuMode::CMOS,
        POM2_TIMING_NTSC.cyclesPerFrame,
        {},   // all 7 slots free
    };
    return cfg;
}

const ProfileConfig& cfgAppleIIc()
{
    // Real //c has NO physical expansion slots — MAME's apple2c()
    // ([D] MAME `apple2e.cpp:5247-5300` @ mame0289) explicitly `device_remove("sl1")` through
    // sl7, then re-adds onboard MOCKINGBOARD at sl4 and DISKIING at sl6.
    // The slot IDs are virtual (firmware $C100/$C200 = SSC printer/modem
    // ports, $C400 = Mouse on ROM 255/0, $C600 = Disk II), and the user must NOT be
    // able to unplug them via the Slot Configuration UI — doing so would
    // wedge the //c boot path.
    static const ProfileConfig cfg{
        SystemProfile::AppleIIc,
        "iic",
        "Apple //c (1984)",
        // //c shipped with several ROM revisions (255, 0, 3, 4). Both 32 KB
        // names probed here hold ROM 0, the 16 KB one ROM 255:
        // [C] the version byte $FBBF (bank 0) reads $00 in
        //     `apple2c-32Kv0.rom` (SHA-1 fb0d644aafaff1352d0816bc8494f6c9913809d5)
        //     and in `3420033a.256` (SHA-1 10767e96cc17bad0970afda3a4146564e6272ba1,
        //     CRC c8b979b3 — the two differ only in their unused $C000 page),
        //     and $FF in `apple2c-16K.rom` (SHA-1 1a9b8aca5e32bb702ddb7791daddd60a89655729).
        // [C] The 32 KB $C500 page carries the SmartPort signature ($C501 =
        //     $20, $C503 = $00, $C505 = $03, $C507 = $00); ROM 255's does not
        //     ($C503 = $CE) — no UniDisk 3.5 on that machine, as
        //     [B] Apple II Technical Notes, UniDisk 3.5 #2 ("the UniDisk 3.5
        //     IIc ROMs and later") says, and [B] Apple IIc Tech Note #7
        //     "Existing Versions" (Nov 1988, text): Original IIc ($FF) "Can
        //     use the IIc external drive only"; 3.5 ROM ($00) "Can use the
        //     IIc external drive and the UniDisk 3.5 drive".
        // ROM 3 / ROM 4 (the memory-expansion revisions) are NOT probed: no
        // file name of theirs is in this list. A 32 KB dump of either loads if
        // renamed — the gate is the ROM's size (`hasAltBank_`), not its
        // revision — but no such dump has been tried here. Try the larger one
        // first.
        //
        // `3420033a.256` is the `apple2c0` part of [D] MAME apple2e.cpp:5915, :6396
        // @ mame0289 — "//c (UniDisk 3.5)", i.e. the ROM whose firmware knows the external UniDisk
        // 3.5. It sits LAST on purpose: it is a fallback for users who own
        // only that dump, not an upgrade. On any 32 KB //c ROM the machine's
        // own firmware drives the external 3.5" as a SmartPort bus device;
        // POM2 answers that bus (IIcExternalSmartPort) for the units of the
        // built-in slot-5 card. The 16 KB rev-255 dump has no 3.5" firmware
        // and keeps the host-served $C500 substitute — a POM2 extension: a
        // real ROM 255 //c cannot reach a UniDisk 3.5 at all.
        { "roms/apple2c-32Kv0.rom", "roms/apple2c-16K.rom",
          "roms/3420033a.256" },
        { "roms/apple2e_char.rom", "roms/apple2_char.rom" },
        /*iieMode=*/true,        // same paging as IIe
        M6502::CpuMode::CMOS,    // //c always shipped 65C02
        POM2_TIMING_NTSC.cyclesPerFrame,
        // builtInSlots: [_, ssc, ssc, _, mouse, smartport35, diskii, _]
        // sl1 + sl2 = the //c's two on-board serial ports, both plugged
        // as `ssc` ("printer port" / "modem port" — see the detailed
        // comment on the sl1 entry below).
        // sl5 = built-in SmartPort (the 32 KB ROM 0/3/4 //c has its
        // SmartPort firmware here for an external 3.5"/hard disk). The
        // card holds the units the user mounts; on a 32 KB ROM the //c's
        // own firmware finds them over the SmartPort bus
        // (IIcExternalSmartPort) and boots them itself, on the 16 KB ROM the
        // card's $C500 page stands in for firmware that dump does not have
        // (project_iic_smartport_boot). sl7 = the rear DB-15 video connector (`iic_rgb_adapter`: the Le Chat Mauve adapter or nothing);
        // sl3 = the internal expansion connector (`iic_expansion_card`: a Mockingboard 4c or nothing).
        {
            std::nullopt,                                // sl0 reserved
            // Real //c has TWO serial ports (two on-board 6551 ACIAs, the
            // SSC's chip; [D] MAME apple2e.cpp:5270-5278 @ mame0289), exposed as
            // SSC-compatible firmware at $C100 (printer port) and $C200 (modem port):
            // [C] both pages of apple2c-32Kv0.rom and apple2c-16K.rom carry $Cn05/07/0B/0C
            // = 38 18 01 31. Apple //c Technical Reference Manual, app. A. POM2 used to
            // put a parallel PrinterCard at sl1 — wrong: the //c had no parallel port, the
            // "printer" name refers to the serial port wired to the ImageWriter DIN.
            BuiltInSlot{"ssc",    "built-in printer port (serial)"}, // sl1
            BuiltInSlot{"ssc",    "built-in modem port (serial)"},   // sl2
            std::nullopt,                                // sl3 (AUX 80-col label)
            // IOU hardware; mouse firmware comes from the system ROM, at
            // $C400 on ROM 255/0 (the dumps probed here); ROM 3/4 put it
            // at $C700 ([B] Apple IIc Tech Note #7).
            BuiltInSlot{"iicmouse",  "IOU mouse (firmware at $C400)"}, // sl4
            BuiltInSlot{"smartport35", "built-in SmartPort"}, // sl5
            BuiltInSlot{"diskii", "built-in Disk II"},   // sl6
            std::nullopt,                                // sl7
        },
        /*noPhysicalSlots=*/true,
    };
    return cfg;
}

const ProfileConfig& cfgAppleIIcPlus()
{
    // Like the //c, the //c+ has no physical expansion slots. MAME's
    // apple2cp() ([D] MAME `apple2e.cpp:5310-5331` @ mame0289) starts from apple2c() and
    // additionally removes sl4 + sl6 to instantiate the IWM directly.
    // The //c+ adds an on-board SmartPort 3.5" path at slot 5 (firmware
    // bank 1 at $C500) on top of the //c's serial + mouse + Disk II. Its
    // rear connector takes an intelligent drive too: the firmware probes it
    // over the SmartPort bus at boot, and IIcExternalSmartPort answers for
    // the slot-5 card's units, numbered from 2 behind the internal drive.
    static const ProfileConfig cfg{
        SystemProfile::AppleIIcPlus,
        "iic+",
        "Apple //c Plus (1988)",
        // //c+ shipped with one 32 KB ROM, ROM 5 (`apple2cp.rom`;
        // [B] Apple IIc Tech Note #7: $FBBF = $05; [D] MAME
        // `ROM_START(apple2cp)` "341-0625-a.256" @ mame0289; [C] apple2cp.rom
        // reads $05 at $FBBF). The boot
        // path needs the MIG (Multidrive Interface Glue, MAME
        // `apple2e.cpp:617-723 mig_r/mig_w` @ mame0289) and a proper IWM at
        // $C0E0-$C0EF — see Memory's $CC00/$CE00 MIG window in
        // romswitch=on mode and the IWM hooks on DiskIICard. Falls
        // back to the older //c 32 KB dump if no //c+-specific ROM
        // exists (`apple2c-32Kv0.rom`, the FIRST entry of the //c order).
        { "roms/apple2cp.rom", "roms/apple2c-plus.rom",
          "roms/apple2c-32Kv0.rom" },
        { "roms/apple2e_char.rom", "roms/apple2_char.rom" },
        /*iieMode=*/true,        // same paging as IIe/IIc
        M6502::CpuMode::CMOS,    // 65C02 at 4 MHz on real silicon
        // The STOCK clock, 1×. The //c Plus's 4 MHz comes from its built-in
        // accelerator (the Zip-compatible CGGA), modelled as a ZipChip that
        // EmulationController::installSocketAccelerator seats on this
        // profile: the ROM unlocks it, sets it fast and locks it at every
        // reset, and drops it to 1 MHz when Esc is held — so the machine
        // runs at 4.09 MHz, slows for slot/speaker accesses as MAME's does,
        // and software can switch it ($C05A/$C05B). Until 2026-10-21 this
        // was a fixed 68180 (4×) budget, Esc did nothing, and the toolbar's
        // "1×" meant 4 MHz on this machine only.
        POM2_TIMING_NTSC.cyclesPerFrame,
        // builtInSlots: [_, ssc(printer), ssc(modem), _, mouse,
        //                smartport35, diskii, _]. Same dual-serial layout
        // as cfgAppleIIc — //c+ inherits the //c's two on-board RS-232
        // ports (Apple //c+ Reference Addendum, MAME apple2cp config).
        {
            std::nullopt,
            BuiltInSlot{"ssc",         "built-in printer port (serial)"}, // sl1
            BuiltInSlot{"ssc",         "built-in modem port (serial)"},   // sl2
            std::nullopt,                                          // sl3 (AUX)
            // [B] Apple IIc Technical Note #7 "Existing Versions" (Nov
            // 1988, text): the mouse moved to slot 7 with ROM 3 (the first
            // memory-expandable //c) and stays there on ROM 4 and the //c
            // Plus's ROM 5; [C] apple2cp.rom's $C700 page carries the
            // mouse's Pascal ID ($C705=$38 $C707=$18 $C70B=$01) and its
            // $C400 page is the memory-expansion driver.
            BuiltInSlot{"iicmouse",     "IOU mouse (firmware at $C700)"},        // sl4
            BuiltInSlot{"smartport35", "built-in SmartPort 3.5\""}, // sl5
            BuiltInSlot{"diskii",      "built-in Disk II (IWM)"},  // sl6
            std::nullopt,                                          // sl7
        },
        /*noPhysicalSlots=*/true,
    };
    return cfg;
}

// European PAL variants. Same ROMs / CPU / slot layout as their NTSC siblings
// — only the machine timing differs (312 lines, ~50 Hz, 20280 cyc/frame). We
// derive them by copying the NTSC config and overriding the timing fields, so
// the (long) //c slot table is never duplicated.
const ProfileConfig& cfgAppleIIePAL()
{
    static const ProfileConfig cfg = [] {
        ProfileConfig c = cfgAppleIIe();
        c.profile              = SystemProfile::AppleIIePAL;
        c.key                  = "iie-pal";
        c.displayName          = "Apple //e Enhanced PAL (50 Hz)";
        c.defaultCyclesPerFrame = POM2_TIMING_PAL.cyclesPerFrame;
        c.videoStandard        = VideoStandard::PAL;
        return c;
    }();
    return cfg;
}

// The French Touch machine: a EUROPEAN unenhanced //e — NMOS 6502 + PAL
// 50 Hz. The 6502-only demo corpus (OLDSKOOL FORT ET VERT and friends:
// "Apple IIe mode (not Enhanced), 6502 required" per its own .nfo) counts
// cycles per scanline with NMOS timings; on a 65C02 the per-line
// `LSR abs,X` dispatcher runs one cycle short (7 → 6 — a real-silicon
// difference, not an emulation artifact) and every mid-scanline raster
// switch drifts one character cell (7 px) per line. Measured by
// `tests/oldskool_raster_probe` (2026-09-02): NMOS = switch locked at
// hpos 26 on every band line, CMOS = sweeping. Until this profile existed
// the demo could not be run as authored: the only PAL //e was the
// Enhanced one, whose 65C02 is soldered (resolveCpuMode rightly refuses
// an NMOS override there).
const ProfileConfig& cfgAppleIIeUnenhancedPAL()
{
    static const ProfileConfig cfg = [] {
        ProfileConfig c = cfgAppleIIeUnenhanced();
        c.profile               = SystemProfile::AppleIIeUnenhancedPAL;
        c.key                   = "iie-u-pal";
        c.displayName           = "Apple //e Unenhanced PAL (50 Hz)";
        c.defaultCyclesPerFrame = POM2_TIMING_PAL.cyclesPerFrame;
        c.videoStandard         = VideoStandard::PAL;
        return c;
    }();
    return cfg;
}

const ProfileConfig& cfgAppleIIcPAL()
{
    static const ProfileConfig cfg = [] {
        ProfileConfig c = cfgAppleIIc();
        c.profile              = SystemProfile::AppleIIcPAL;
        c.key                  = "iic-pal";
        c.displayName          = "Apple //c PAL (Le Chat Mauve)";
        c.defaultCyclesPerFrame = POM2_TIMING_PAL.cyclesPerFrame;
        c.videoStandard        = VideoStandard::PAL;
        // This profile IS the European //c fitted with the Le Chat Mauve RGB
        // "Adaptateur IIc" on its DB-15 video-expansion connector — the card
        // that gives it Péritel RGB output (the whole reason the profile
        // exists). Wire it as an on-board fixture at sl7 (the canonical Chat
        // Mauve slot) so the adapter is always present, like the //c's other
        // built-ins. Plain //c (NTSC) leaves it user-pluggable instead.
        c.builtInSlots[7] = BuiltInSlot{
            "chatmauve", "built-in Le Chat Mauve RGB (Adaptateur IIc)"};
        return c;
    }();
    return cfg;
}

}  // namespace

const ProfileConfig& profileConfig(SystemProfile p)
{
    switch (p) {
        case SystemProfile::AppleII:            return cfgAppleII();
        case SystemProfile::AppleIIPlus:        return cfgAppleIIPlus();
        case SystemProfile::AppleIIeUnenhanced: return cfgAppleIIeUnenhanced();
        case SystemProfile::AppleIIe:           return cfgAppleIIe();
        case SystemProfile::AppleIIc:           return cfgAppleIIc();
        case SystemProfile::AppleIIcPlus:       return cfgAppleIIcPlus();
        case SystemProfile::AppleIIePAL:        return cfgAppleIIePAL();
        case SystemProfile::AppleIIcPAL:        return cfgAppleIIcPAL();
        case SystemProfile::AppleIIeUnenhancedPAL:
                                          return cfgAppleIIeUnenhancedPAL();
    }
    return cfgAppleIIPlus();   // unreachable, silences compiler
}

SystemProfile profileFromKey(std::string_view key)
{
    if (key == "ii"   || key == "apple2"   || key == "appleii")     return SystemProfile::AppleII;
    if (key == "ii+"  || key == "iiplus"   || key == "apple2plus"
        || key == "appleiiplus" || key == "ii-plus")                return SystemProfile::AppleIIPlus;
    if (key == "iie-u" || key == "iie-unenh" || key == "iie-unenhanced"
        || key == "iieunenhanced" || key == "apple2e-1983"
        || key == "//e-u")                                          return SystemProfile::AppleIIeUnenhanced;
    if (key == "iie"  || key == "apple2e"  || key == "appleiie"
        || key == "//e")                                            return SystemProfile::AppleIIe;
    if (key == "iic"  || key == "apple2c"  || key == "appleiic"
        || key == "//c")                                            return SystemProfile::AppleIIc;
    if (key == "iic+" || key == "iicplus" || key == "apple2cplus"
        || key == "apple2cp" || key == "//c+"
        || key == "appleiicplus")                                   return SystemProfile::AppleIIcPlus;
    if (key == "iie-u-pal" || key == "iieupal" || key == "iie-unenh-pal"
        || key == "//e-u-pal" || key == "apple2e-1983-pal"
        || key == "frenchtouch")                 return SystemProfile::AppleIIeUnenhancedPAL;
    if (key == "iie-pal" || key == "iiepal" || key == "apple2e-pal"
        || key == "//e-pal")                                        return SystemProfile::AppleIIePAL;
    if (key == "iic-pal" || key == "iicpal" || key == "apple2c-pal"
        || key == "//c-pal" || key == "chatmauve")                  return SystemProfile::AppleIIcPAL;
    return SystemProfile::AppleIIPlus;
}

std::string_view profileKey(SystemProfile p)
{
    return profileConfig(p).key;
}

bool isIicExpansionConnector(const ProfileConfig& cfg, int slot)
{
    return cfg.noPhysicalSlots && slot == 3;
}

std::string slotCardSettingKey(const ProfileConfig& cfg, int slot)
{
    if (isIicExpansionConnector(cfg, slot)) return "iic_expansion_card";
    // The //c's rear DB-15 RGB adapter is not the //e's slot 7: sharing the
    // key made adding the adapter on a //c overwrite the //e's slot-7 card
    // (and removing it erase the //e's Chat Mauve) — the same clobber the
    // slot-3 key was split for.
    if (cfg.noPhysicalSlots && slot == 7) return "iic_rgb_adapter";
    return "slot_" + std::to_string(slot) + "_card";
}

bool slotKeyShouldPersist(const ProfileConfig& cfg, int slot,
                          std::string_view cardKey, std::string_view savedKey,
                          std::string_view droppedKey)
{
    if (cardKey.empty() && !savedKey.empty() && savedKey == droppedKey)
        return false;
    return slotKeyIsUserChoice(cfg, slot, cardKey, savedKey);
}

bool slotKeyIsUserChoice(const ProfileConfig& cfg, int slot,
                         std::string_view cardKey, std::string_view savedKey)
{
    if (slot < 1 || slot > 7) return false;
    // Profile-forced built-in (//c/+ on-board SSC / Mouse / SmartPort /
    // Disk II, //c PAL's on-board Le Chat Mauve): the live slot map holds
    // the PROFILE's card, not the user's saved choice.
    if (cfg.builtInSlots[static_cast<size_t>(slot)].has_value()) return false;
    // No-physical-slots machine (//c, //c+): the non-built-in connectors
    // don't exist, so the live map is force-emptied at profile-apply time.
    // The ONE user-controllable peripheral there is the Le Chat Mauve rear
    // DB-15 adapter — that choice persists in BOTH directions: writing
    // "chatmauve", and writing "" over a previously-saved "chatmauve"
    // (= the user removed the adapter; without the savedKey clause the
    // removal could never stick and the stale key resurrected the adapter
    // on every launch). An "" over anything else stays skipped so the
    // force-emptied virtual slots never clobber a //e card layout.
    // The //c-class internal expansion connector has its own key
    // (`slotCardSettingKey`), so its choice persists in BOTH directions —
    // fitting a Mockingboard 4c and removing it — without touching a //e's
    // `slot_3_card`. The 4c is a Mockingboard A/C-class PSG board (two AYs,
    // one 6522, no SSI263): nothing else goes on that header.
    if (cfg.noPhysicalSlots && slot == 3)
        return cardKey.empty() || cardKey == "mockingboard";
    if (cfg.noPhysicalSlots && cardKey != "chatmauve" &&
        savedKey != "chatmauve") return false;
    return true;
}

const std::array<SystemProfile, 9>& allProfiles()
{
    // Display order: NTSC machines chronologically, then the PAL block —
    // Unenhanced //e before Enhanced //e (same pairing as the NTSC side),
    // //c Le Chat Mauve last. NOT enum order: AppleIIeUnenhancedPAL was
    // appended to the enum after release, but reads in its natural place.
    static const std::array<SystemProfile, 9> all = {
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
    return all;
}

std::uint32_t snapshotMachineId(SystemProfile p)
{
    // FNV-1a over the canonical persistence key. Any non-trivial hash would
    // do; what matters is that the input is the KEY (stable by contract,
    // since state.cfg and `--preset` both carry it) and that the result is
    // forced non-zero, because 0 means "no identity recorded" on the wire.
    std::uint32_t h = 2166136261u;
    for (const char c : profileConfig(p).key) {
        h ^= static_cast<std::uint8_t>(c);
        h *= 16777619u;
    }
    return h ? h : 1u;
}

std::string_view profileNameForMachineId(std::uint32_t id)
{
    if (id == 0) return {};
    for (const SystemProfile p : allProfiles())
        if (snapshotMachineId(p) == id) return profileConfig(p).displayName;
    return {};
}

std::optional<SystemProfile> defaultProfileForRoms(
    const std::function<bool(SystemProfile)>& romLoads, bool allowIIe)
{
    if (!romLoads) return std::nullopt;
    if (allowIIe && romLoads(SystemProfile::AppleIIePAL)) return SystemProfile::AppleIIePAL;
    if (romLoads(SystemProfile::AppleIIPlus)) return SystemProfile::AppleIIPlus;
    // `--ii-plus` asked for the ][+ precisely to stay off the //e-class path.
    if (!allowIIe) return std::nullopt;
    if (romLoads(SystemProfile::AppleIIcPAL)) return SystemProfile::AppleIIcPAL;
    // Any other machine rather than none: a user whose one dump is an
    // original ][, a 1983 //e or a //c Plus kept an empty screen.
    for (const SystemProfile p : allProfiles())
        if (romLoads(p)) return p;
    return std::nullopt;
}

bool profileUsesLowerRomHalf(SystemProfile p)
{
    return p == SystemProfile::AppleIIc ||
           p == SystemProfile::AppleIIcPlus ||
           p == SystemProfile::AppleIIcPAL;
}

std::array<int, 7> bootScanOrder(SystemProfile p)
{
    switch (p) {
        case SystemProfile::AppleIIc:
        case SystemProfile::AppleIIcPAL:  return {6, 5, 7, 4, 3, 2, 1};
        case SystemProfile::AppleIIcPlus: return {5, 6, 7, 4, 3, 2, 1};
        default:                          return {7, 6, 5, 4, 3, 2, 1};
    }
}

}  // namespace pom2
