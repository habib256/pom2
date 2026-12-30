// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// TMS9918 Video Display Processor emulation
// Implements the P-LAB Apple-1 Graphic Card
// https://p-l4b.github.io/graphic/

// Imported from POM1 (github.com/habib256/pom1, src/TMS9918.*, the same
// author's Apple-1 emulator, where it drives the P-LAB Graphic Card) for the
// E-Z Color Graphics Interface (EzColorCard.h). Kept as close to POM1's as
// possible so the two can be synced: the namespace is pom2::tms, the
// pom1::Peripheral base and POM1's SnapshotIO are gone (appendState /
// loadState instead), and the NTSC frame is defined here. Paths, options and
// port addresses named in this file are POM1's ($CC00/$CC01 = the E-Z
// Color's even/odd $C0nX). Every "meisei vdp.c:N" here and in TMS9918.cpp
// is pipagerardo/meisei src/vdp.c @ 1f0c777a46be (yksoft1's fork runs ~6
// lines lower).

#ifndef TMS9918_H
#define TMS9918_H

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstddef>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "Tms9918BeamClock.h"
#include "Tms9918Diagnostics.h"   // POD DropDiagnostics, re-exported below

class TMS9918
{
public:
    std::string_view name() const { return "TMS9918"; }

    static constexpr int kScreenWidth  = 256;
    static constexpr int kScreenHeight = 192;
    static constexpr int kVramSize     = 0x4000; // 16 KB

    // POM2's display frame, not the chip's: [B] TI Data Manual (Nov 1982) p. 3-8, Table 3-3 gives
    // borders of 13 / 15 / 27 / 24 pixels (284×243). The active
    // 256×192 image sits centred inside a 288×216 frame (12-line top/bottom,
    // 16-px left/right border bands — half of openMSX's 24/32 overscan to
    // give the active image more prominence in the Hardware → Graphic Card
    // window). R7 lower 4 bits paints the border (cf. sketchs/doc/Programming_TMS9918.md
    // §27 "Text mode borders" and overscan rendering).
    static constexpr int kBorderTop    = 12;
    static constexpr int kBorderBottom = 12;
    static constexpr int kBorderLeft   = 16;
    static constexpr int kBorderRight  = 16;
    static constexpr int kFullWidth    = kScreenWidth  + kBorderLeft + kBorderRight;  // 288
    static constexpr int kFullHeight   = kScreenHeight + kBorderTop  + kBorderBottom; // 216

    // Chip-type dispatch — POM1 emulates one of several silicon
    // variants. Default is TMS9918A (NTSC, what the P-LAB Apple-1
    // Graphic Card carries). Toshiba clones (T7937A / T6950) have
    // factory-fixed addressing that suppresses Bug N°8 sprite cloning;
    // V9938 / V9958 (Yamaha MSX2+) likewise. The dispatch is currently
    // limited to controlling cloning behaviour — frame timing stays
    // NTSC across types because POM1's host machine is a 1.022 MHz
    // 6502 Apple-1, not a Z80 MSX.
    enum class ChipType : uint8_t {
        TMS9918A = 0,   // TI NTSC (default — Apple-1 + P-LAB Graphic Card)
        TMS9929A,       // TI PAL (313 lines — POM1 frame timer is NTSC, label only)
        TMS9118,        // TI NTSC simplified (functional alias)
        TMS9128,        // TI PAL simplified (functional alias)
        TMS9129,        // TI PAL alt (functional alias)
        T7937A,         // Toshiba — no sprite cloning
        T6950,          // Toshiba — no sprite cloning
    };

    struct Snapshot {
        std::array<uint8_t, 0x4000> vram{};
        std::array<uint8_t, 8> regs{};
        uint8_t statusReg = 0;
        bool siliconStrictMode = false;
        ChipType chipType = ChipType::TMS9918A;   // drives Bug N°8 cloning in renderToBuffer
        // Persistent 288×216 RGBA framebuffer rendered progressively at the
        // emulation-thread side (per scanline crossing). The UI reads this
        // verbatim — no further per-snapshot rendering is required. Mid-frame
        // R7 / R1 / VRAM changes affect only the lines drawn *after* the
        // change, matching silicon's progressive raster behaviour.
        std::array<uint32_t, kFullWidth * kFullHeight> framebuffer{};
    };

    TMS9918();

    // I/O interface (in POM2 called from EzColorCard::deviceSelectRead/Write).
    // `inFlightCycles`: how far into the current instruction the access
    // falls — advanceCycles() runs at instruction boundaries, so without it
    // the access window is judged at the instruction's first cycle (bug hunt
    // 2026-12-17). 0 = at frameCycleCounter, as before (POM1's callers).
    void     writeData(uint8_t value, int inFlightCycles = 0);    // $CC00 write
    uint8_t  readData(int inFlightCycles = 0);                    // $CC00 read
    void     writeControl(uint8_t value, int inFlightCycles = 0); // $CC01 write
    uint8_t  readControl();               // $CC01 read

    // Cycle counting — generates frame flag (~60 Hz)
    void advanceCycles(int cycles);

    // Silicon-accuracy checks used by real-hardware presets. When enabled,
    // R1 bit 7 selects the 4K/16K DRAM mapping (all 16 KB stay reachable,
    // rearranged — remapVramForR1Bit7) and data-port accesses and
    // read-address prefetches (other control writes are never gated) must leave enough 6502 cycles for the VDP's internal access window.
    void setSiliconStrictMode(bool enabled);
    bool isSiliconStrictMode() const { return siliconStrictMode; }

    // When true, reset() seeds VRAM with mt19937 noise instead of the MSX1
    // bistable $FF/$00 alternation — closer to what warm P-LAB DRAM actually
    // shows on cold boot, and surfaces uninitialised-VRAM bugs under strict
    // mode. Default = false to preserve historical tests / snapshots.
    void setVramNoiseOnReset(bool enabled) { vramNoiseOnReset = enabled; }
    bool isVramNoiseOnReset() const { return vramNoiseOnReset; }

    // "Hostile frame-flag" model — worst-case TMS9918/9928/9929 silicon where
    // the status-register frame flag (F, bit 7) NEVER registers to the CPU.
    // [B] TI Data Manual § 2.3 p. 2-11 (page image): "asynchronous reads will
    // cause the frame flag (F) bit to be reset and therefore missed". Its width: [A]
    // second-hand, araubi, `flagtest.asm`, Toshiba HX-10D (TMS9918A), published 2026-12-09
    // (openMSX doc/internal/vdp-status-race/msx1/README.md @ 8580ee336583; photo read): polls
    // 39 to 134 Z80 T-states apart lose 22 to 6 frames in 1000, a window of ~1 T = 0.28 us
    // (~0.5 us on an HX-21's TMS9928A). A 7-cycle BIT / BPL loop misses about one frame in 25 on
    // the chip; POM2's reads NEVER lose F. [F] Where the window lies around F. A program that
    // spins on F with an UNBOUNDED poll (`BIT $CC01 / BPL`) then freezes: this
    // is why TMS_Rogue was black on Claudio's Replica-1 yet fine in POM1 (which
    // sets F deterministically every frame). Turning this ON makes any naked
    // WAIT_VBLANK hang and any bounded/timed one survive — a stress test for
    // vblank-wait robustness. Since juillet 2026 every shipped title syncs via
    // WAIT_VBLANK_SAFE (bounded poll, tms9918.inc) and the burn gate
    // (tools/verify_codetank_roms.py) runs a hostile-F boot pass per scenario.
    // NOT bundled into siliconStrictMode: hostile-F models a broken/worst-case
    // chip, not the normal strict timing. Opt-in via --tms-frameflag-hostile.
    // Default OFF.
    void setFrameFlagHostile(bool enabled) { frameFlagHostile = enabled; }
    bool isFrameFlagHostile() const { return frameFlagHostile; }

    // Cumulative count of data-port writes, reads and prefetches that came
    // before the last access was served (siliconStrictMode).
    // Exposed in the status bar next to the STRICT/FANTASY tag so users can
    // see at a glance how often a program violates the access window.
    uint64_t droppedWriteCount() const { return droppedWrites; }
    void resetDroppedWriteCount();

    // Drop diagnostics — fine-grained per-PC histogram + per-port + per-mode
    // breakdown. Reset on `setSiliconStrictMode()` and `resetDroppedWriteCount()`
    // so a "test run" can be bounded by a strict-mode toggle. Exposed read-only;
    // dump via `dumpDropDiagnostics()` for human-readable triage of the offending
    // STA sites and modes.
    // Defined in Tms9918Diagnostics.h (the POD split-out) and re-exported here
    // so every `TMS9918::kSlotTable*` / `TMS9918::DropDiagnostics` spelling in
    // the codebase keeps compiling unchanged.
    using SlotTableId = pom2::tms::Tms9918SlotTableId;
    static constexpr SlotTableId kSlotTableScreenOff = pom2::tms::kSlotTableScreenOff;
    static constexpr SlotTableId kSlotTableGfx12     = pom2::tms::kSlotTableGfx12;
    static constexpr SlotTableId kSlotTableGfx3      = pom2::tms::kSlotTableGfx3;
    static constexpr SlotTableId kSlotTableText      = pom2::tms::kSlotTableText;
    static constexpr SlotTableId kSlotTableCount     = pom2::tms::kSlotTableCount;

    // ── VDP transmission zones (CPU → VRAM access windows) ───────────────────
    // The 6502 may only push a byte to $CC00/$CC01 when the VDP's internal
    // raster is not using the VRAM bus. Which window is open — and therefore
    // the MINIMUM cycle gap a back-to-back burst must leave to avoid a dropped
    // write — depends entirely on what the chip is doing *right now*. There are
    // exactly five zones, detected by transmissionZone() from two inputs:
    //   • display-enable  = R1 bit 6  (regs[1] & 0x40)
    //   • vertical retrace = frameCycleCounter >= kActiveDisplayCycles
    // and, while the visible area is being drawn, the active video mode.
    //
    //   Zone          Detection                              Slot table   min gap
    //   ----          ---------                              ----------   -------
    //   Blanked       display OFF (any line)                 ScreenOff    ~2 c
    //   VBlank        display ON, retrace but its last line  ScreenOff    ~2 c
    //   ActiveGfx12   display ON, visible, Graphics I/II     Gfx12        slot-derived
    //   ActiveText    display ON, visible, Text (M1)         Text         slot-derived
    //   ActiveMulti   display ON, visible, Multicolor (M2)   Gfx3         slot-derived
    //
    // Blanked + VBlank are the two FREE zones (dense ScreenOff slots, drain
    // ~2 c) — a bulk burst there needs no per-byte silicon-strict pad. The
    // three Active* zones gate the bus via their mode-specific slot tables;
    // the minimum gap is whatever the next free slot yields (D28 + slot lookup,
    // PURE openMSX timing — no artificial floor). See
    // doc/TMS9918_TRANSFER_WINDOWS.md.
    enum class TransmissionZone : uint8_t {
        Blanked = 0,   // display off — free window
        VBlank,        // display on, vertical retrace — free window
        ActiveGfx12,   // display on, visible, Graphics I / II
        ActiveText,    // display on, visible, Text
        ActiveMulti,   // display on, visible, Multicolor
    };
    // Precise zone the chip is in at the current frameCycleCounter + regs.
    TransmissionZone transmissionZone(int inFlight = 0) const;
    static bool zoneIsFree(TransmissionZone z) {
        return z == TransmissionZone::Blanked || z == TransmissionZone::VBlank;
    }
    static std::string_view zoneName(TransmissionZone z);
    using DropDiagnostics = pom2::tms::Tms9918DropDiagnostics;
    const DropDiagnostics& dropDiagnostics() const { return dropStats; }
    // Pretty-print the diagnostics to a stream (stderr by default).
    // Format: header + table breakdown + port breakdown + top-N PC histogram.
    void dumpDropDiagnostics(std::FILE* out = stderr, int topN = 16) const;

    // /INT line state. The TMS9918 silicon pulls /INT low when R1 bit 5
    // (IRQ enable) is set AND status bit 7 (F frame flag) is sticky;
    // reading $CC01 clears F → /INT self-de-asserts on the next CPU tick.
    //
    // **The P-LAB card DOES wire /INT to the 6502 /IRQ** — Parmigiani
    // verified the trace on real hardware. The Nippur72 software never
    // relies on it (it polls $CC01 bit 7), but the line is physically
    // there, so POM1 wires it by default (`irqStrapped == true`).
    // irqAsserted() then mirrors the silicon: R1.5 (IRQ enable) AND
    // status.7 (F flag). Like the real card, the request stays harmless
    // until the program does CLI, so polling-only Nippur72 code is
    // unaffected. The toggle is kept so a hypothetical un-wired card can
    // be modelled with `setIrqStrapped(false)`.
    // Cf. sketchs/doc/Programming_TMS9918.md §18 Bug N°2.
    bool irqAsserted() const {
        if (!irqStrapped) return false;
        return (regs[1] & 0x20) && (statusReg & 0x80);
    }
    /// Cycles since the frame flag's instant in this frame; negative before it.
    int cyclesSinceFrameFlag() const { return frameCycleCounter - kFrameFlagCycles; }
    void setIrqStrapped(bool on) { irqStrapped = on; }
    bool isIrqStrapped() const   { return irqStrapped; }

    // Caller's program counter at the moment of the next VDP access.
    // EzColorCard::deviceSelectWrite sets it before a port WRITE (reads do
    // not), so the drop trace can name the offending STA site directly
    // (e.g. "drop at PC=$5A04" instead of grepping the source for the
    // matching value). Note: PC is sampled mid-instruction — for a
    // 3-byte `STA $C0B0` the captured PC = (STA addr + 3), so the user
    // looks for the STA at PC-3 in the disassembly.
    void setLastAccessPc(uint16_t pc) { lastAccessPc = pc; }

    // Two resets, as the hardware has two. reset() is POWER-ON: VRAM gets
    // its power-on contents (the MSX1 bistable pattern or noise, above), the
    // registers and the counters are cleared, the picture goes white.
    // resetPin() is the chip's /RESET line alone: registers R0 and R1 (R2-R7 keep
    // their values, TI Data Manual § 2.1.7), status, the
    // two-byte latch, the VRAM pointer, the read-ahead, a pending access and
    // the raster cursors — but NOT the DRAM ([D] MAME device_reset,
    // tms9928a.cpp:766-791 @ mame0289). [B] TI § 2.1.7: no refresh while /RESET is
    // low; [F] what a long press loses. A card on a bus
    // whose RESET is Ctrl-Reset needs this one. The picture is rebuilt from
    // the surviving VRAM. reset() = VRAM fill + resetPin(). (POM2, bug hunt
    // 2026-10-31; for POM1 to pick up.)
    void reset();
    void resetPin();

    // ── Editor seam (TMS9918 Paint) ──────────────────────────────────────────
    // Direct VRAM / register writes from the host-side paint editor. Unlike a
    // CPU-bus access these bypass the $CC00/$CC01 port protocol and the
    // silicon-strict access-window drain entirely — they are an out-of-band UI
    // edit, not emulated 6502 traffic, so they never count as dropped writes.
    // Each marks the snapshot dirty; call editorRebuildFramebuffer() once after
    // a batch to repaint the live framebuffer immediately (even while paused).
    void editorPokeVram(uint16_t addr, uint8_t value)
    { vram[addr & (kVramSize - 1)] = value; snapshotDirty = true; }
    void editorSetRegister(uint8_t index, uint8_t value)
    { if (index < 8) { regs[index] = value; snapshotDirty = true; } }
    void editorRebuildFramebuffer() { rebuildFramebufferFromVram(); }
    // Read-only VRAM view for the editor (16 KB).
    const uint8_t* vramData() const { return vram.data(); }
    const uint8_t* regsData() const { return regs.data(); }
    // Debug reads: the status register and the VRAM pointer as they stand,
    // without the side effects of a port read (F / 5S / C stay set).
    uint8_t  statusRegister() const { return statusReg; }
    uint16_t vramAddress() const { return vramAddr; }
    // Copy the active 256×192 region of the live framebuffer (the chip's own
    // rendered output, exactly what the Graphic Card window shows) into `out`,
    // stripping the 16/12-px R7 border. Lets the paint editor display the real
    // card image instead of re-deriving it from VRAM.
    void copyActiveFramebuffer(uint32_t* out) const {
        for (int y = 0; y < kScreenHeight; ++y) {
            const uint32_t* src = &framebuffer[(y + kBorderTop) * kFullWidth + kBorderLeft];
            for (int x = 0; x < kScreenWidth; ++x) out[y * kScreenWidth + x] = src[x];
        }
    }

    // Round-trip the architecturally-visible VDP state through a .snap file.
    // Captured: VRAM (16 KB) + 8 mode regs + statusReg + $CC01 two-byte
    // latch state + vramAddr + readAheadBuffer + frameCycleCounter +
    // pendingDrainCycles + per-line raster cursors + siliconStrictMode +
    // irqStrapped + chipType. NOT captured: 288×216 framebuffer (regenerated
    // on next progressive render via snapshotDirty), drop diagnostics
    // (session-only), lastAccessPc.
    /// POM1's serialize / deserialize, as bytes. loadState is all-or-nothing:
    /// false (nothing changed) on a short blob.
    void appendState(std::vector<uint8_t>& out) const;
    bool loadState(const uint8_t* data, std::size_t len);
    static constexpr std::size_t kStateBytes = 0x4000 + 8 + 1 + 1 + 1 + 2 + 1 + 4 * 4 + 1 + 1 + 1;
    /// For a rewind replay's check (POM2, EzColorCard::appendReplayWitness):
    /// appendState's fields but the 16 KB, which the caller digests, as a
    /// loadState leaves them (a pending access normalised the same way).
    /// lastScanlineRendered stays out: a render cursor no guest read sees,
    /// which loadState re-seats from the beam (beamRenderLine) — a replay
    /// that catches up in the lower border sets it to 191 where the run it
    /// repeats, painting the bottom border, set 192.
    void appendWitnessRegisters(std::vector<uint8_t>& w) const
    {
        const bool pending = pendingCpuAccess && pendingDrainCycles > 0 && pendingDrainCycles < 4096;
        w.insert(w.end(), regs.begin(), regs.end());
        const uint32_t fields[] = {
            statusReg, controlLatch, latchIsSecond ? 1u : 0u, vramAddr, readAheadBuffer,
            static_cast<uint32_t>(frameCycleCounter),
            pending ? static_cast<uint32_t>(pendingDrainCycles) : 0u,
            pending ? static_cast<uint32_t>(pendingKind) | static_cast<uint32_t>(owedIncrements) << 8 : 0u,
            static_cast<uint32_t>(lastScanlineProcessed),
            siliconStrictMode ? 1u : 0u, irqStrapped ? 1u : 0u, static_cast<uint32_t>(chipType) };
        for (const uint32_t f : fields)
            for (int shift = 0; shift < 32; shift += 8) w.push_back(static_cast<uint8_t>(f >> shift));
    }
    /// The live 288×216 picture, borders included (0xAABBGGRR).
    const uint32_t* framebufferData() const { return framebuffer.data(); }

    void copySnapshot(Snapshot& out);

    // Render from snapshot into a 256×192 RGBA pixel buffer (kScreenWidth × kScreenHeight).
    // IM_COL32 byte order matches GL_RGBA / GL_UNSIGNED_BYTE, so the buffer can be uploaded
    // directly to an OpenGL texture for nearest-neighbour display at arbitrary window sizes.
    static void renderToBuffer(uint32_t* pixels, const Snapshot& snap);

    // Render with R7-coloured borders into a 288×216 RGBA buffer. The 256×192
    // active image is centred at offset (kBorderLeft, kBorderTop). Outside
    // the active rect, every pixel is painted with kPalette[regs[7] & 0x0F]
    // — the silicon's overscan/border colour. Used by the Hardware →
    // TMS9918 panel so users can see colours that touch only R7 (typical
    // demo "rainbow line" effects use the border bands as a separate
    // canvas from the main playfield).
    static void renderToBufferWithBorder(uint32_t* pixels, const Snapshot& snap);

    // TMS9918A color palette (packed RGBA).
    // [B] TI TMS9918A/9928A/9929A Data Manual (Nov 1982) Table 2-3 p. 2-17 (page
    // image): the 9928A's Y, R-Y, B-Y, its 0.47 V taken as zero, then
    // Y = .299 R + .587 G + .114 B. All 15 colours recomputed, within one count.
    // [D] MAME tms9928a.cpp @ mame0289 — the same table and method, same values.
    // [F] The 9918A's own composite colours: the table gives only their luminance
    // and chroma amplitude, no phase. [B] TI § 3.6.1 p. 3-8 (page image): made from
    // an internal six-phase 3.58 MHz clock, "not exact equivalents to the standard
    // NTSC colors". Settled by: a capture of a real 9918A.
    static const uint32_t kPalette[16];

    // Hybrid-mode detector: true when 2 or more of M1/M2/M3 are set.
    // No caller in POM2 (kept from POM1).
    static bool isIllegalModeRegs(const uint8_t* regs);

    // ChipType selection — the enum itself is declared above Snapshot (the
    // snapshot carries it so renderToBuffer applies the right cloning rule).
    void setChipType(ChipType ct) { chipType = ct; }
    ChipType getChipType() const { return chipType; }
    bool isToshibaChip() const {
        return chipType == ChipType::T7937A || chipType == ChipType::T6950;
    }

    // Bug N°8 cloning trigger ([D] meisei vdp.c:592 condition). Returns
    // true when the chip's sprite-cloning hack actually fires:
    // M1 (R1 bit 4) NOT set AND M3 (R0 bit 1) set AND R4 bits 0-1
    // not both set, on TI/NMOS silicon. Toshiba clones short-circuit
    // to false. Independent of `isIllegalModeRegs` — clone ghosts
    // appear in legal Mode II setups too (e.g. MSX1 demos that set
    // R4=$00 to mirror the pattern table).
    static bool isCloningActive(const uint8_t* regs, ChipType chip = ChipType::TMS9918A);

    // HBlank query API (per openMSX `VDP::getHR()`, VDP.hh:948-961).
    // Returns true when the simulated raster is currently in the
    // horizontal blanking interval. The slot-table porting (Bug N°1)
    // already covers HBlank timing for VRAM-write gating; this method
    // just exposes the predicate for callers that need to query it
    // explicitly (debugging, cycle-precise demos).
    bool inHBlank() const;

    // Étape 0 — beam/CPU sync. Call from the MMIO write path BEFORE a
    // register/VRAM mutation so the change splits the scanline at the exact
    // beam pixel. inFlightCycles = CPU cycles already accumulated for the
    // in-flight instruction (sub-instruction accuracy; mirrors the GEN2
    // video-event journal idiom). No-op in VBlank. A blanked
    // screen splits too: it shows the backdrop, so a new R7 is seen from the
    // beam on, and R1's unblank must find the lines above drawn blank ([D]
    // openMSX VDP.cc:1385-1387 @ a0a4f24199: it takes effect at the next
    // line). Until 2026-12-23 a blanked display was skipped here.
    void renderBeamCatchUp(int inFlightCycles);

    // Étape 1 — beam/CPU sync for the sprite status. Call from the MMIO read
    // path BEFORE returning $CC01 so 5S / collision / index reflect the beam's
    // scanline at the exact read cycle (not just as of the last advanceCycles).
    // Same in-flight idiom; the scan moves a line at a time.
    void syncSpriteScanToBeam(int inFlightCycles);
    // The same for F (POM2, bug hunt 2026-12-22): a status read whose cycle
    // lies at or past the frame flag's instant sees F, though advanceCycles
    // raises it only after the instruction — which then does not raise it
    // again. The instant, and its sources: kFrameFlagCycles.
    void syncFrameFlagToBeam(int inFlightCycles);

    // Public timing constants (per openMSX VDP.hh / VDP.cc TMS9918A NTSC).
    static constexpr int kHBlankLenText = 404;     // VDP ticks
    static constexpr int kHBlankLenGfx  = 312;     // VDP ticks

    // One VDP frame in nominal CPU cycles (1.022727 MHz) — the TMS9918A's OWN
    // frame, not the 59.94 Hz NTSC broadcast field (262.5 lines, 17062 cycles)
    // this used to be. The VDP draws 262 non-interlaced lines of 342 pixel
    // clocks at 10.738635 MHz / 2 = 59.922 Hz. The 6502's nominal clock is
    // 14.31818 MHz / 14 and the VDP pixel clock 14.31818 MHz x 3/8, so one
    // pixel clock is 4/21 CPU cycle: 342 x 262 x 4 / 21 = 17 067.43 cycles —
    // the same figure as kVdpTicksPerLine (1368) x 262 / kVdpTicksPerCpuCycle
    // (21), which the slot-table and beam model already used, so with 17062
    // the beam wrapped ~5 cycles before its last line ended. Rounded to
    // 17 067: 0.43 cycle a frame (0.0025 %) against the 0.03 % of 17 062.
    // Ported from POM1 989d019b (2026-11-15).
    // [B] TMS9918A data manual (TI) — 342 clocks x 262 lines, on the
    //     10.738635 MHz crystal the chip requires, so on ANY card carrying it.
    // [B] Both cards carry their own crystal, asynchronous to the computer's:
    //     P-LAB Apple-1 Graphic Card doc rev 0.4 § 5 (POM1's card) and the
    //     E-Z Color's X1, 10.7386 MHz (BYTE, August 1982, Fig. 4 p. 65).
    // [B] The VDP crystal is 10.738635 MHz ± 0.005 % (TI Data Manual § 4.2.3
    //     p. 4-4, text layer; § 3.6 p. 3-8 prints "(± 0.005) MHz", page image).
    // [F] The two crystals are independent, so the real phase between CPU and
    //     beam drifts by their tolerance; this fixes the NOMINAL ratio only.
    //     Settled by: a capture of /INT against PHI0 on a real card.
    //     An Apple's NTSC frame is 17030 of POM2's cycles, not 17067: the
    //     E-Z Color converts (EzColorCard::setStandardClock).
    static constexpr int kVdpClocksPerLine = 342;
    static constexpr int kCyclesPerFrame = (kVdpClocksPerLine * 262 * 4) / 21;
    static_assert(kCyclesPerFrame == 17067, "342 x 262 VDP clocks at 4/21 CPU cycle each");
    // Total NTSC scanlines, VBlank included. Named because it appeared as a
    // bare 262 in three places — beamGeometry() and two hand-rolled copies of
    // the cycle→line division that pom2::tms::rawLineAt now owns.
    static constexpr int kTotalScanlines = 262;
    // Active display covers 192 of the 262 NTSC scanlines; the remaining 70
    // are VBlank. Sized in CPU cycles so transmissionZone() can decide
    // whether the beam is currently scanning visible pixels (window = strict)
    // or in VBlank (window = relaxed). Driven by frameCycleCounter, NOT by
    // statusReg bit 7 — that flag is sticky-until-readControl, so software
    // that never polls $CC01 (e.g. Galaga) leaves it set indefinitely and
    // would otherwise free-pass every cycle as "VBlank".
    //
    // NOTE it is the LAST cycle of the last active line, not the first cycle of
    // VBlank: the expression floors where the line boundary ceils, so the two
    // differ by one. Pinned by tms9918_per_scanline.
    static constexpr int kActiveDisplayCycles = (kCyclesPerFrame * kScreenHeight) / kTotalScanlines;
    // F and /INT: the start of line 193, one line AFTER the picture. [A] second-hand: hap, Canon V-20
    // (TMS9929), "triggered at the start of line 193 ... instead of at the start of 192 like on my
    // MSX2"; dvik, the same on a VG8020, Dutch, Swedish and US CX5M, "about 200 T-States later" (228 a
    // line), msx.org "MSX1 vblank int 1 line later than expected", 2009-01-03/04. [A] second-hand:
    // Overflow's IO demo (2015, test-inc.z80 test_t5s, run on seven MSX1): 5S for line 0 comes 120.0
    // lines after F on a PAL MSX1, not 121. [B] TI Data Manual § 2.1.5 p. 2-4: 4300 us free after the
    // interrupt = 4331 from here to kSpritePickCycles, 4395 from line 192; § 2.3.3 p. 2-11: 5S on "lines
    // 0 to 192" while F = 0. § 2.3.1 has "the end of the raster scan of the last line of the active
    // display", read as line 191 until 2026-12-25. [D] meisei msx.c:168-173 @ 1f0c777a46be, the same.
    // [F] The cycle, within about 7; no E-Z Color timed. Settled by: /INT against the video on a scope.
    static constexpr int kFrameFlagCycles = (kCyclesPerFrame * (kScreenHeight + 1) + kTotalScanlines - 1) / kTotalScanlines;
    // The first cycle of line 261, where the free window ends when there are sprites. INFERRED,
    // not measured, from two [B] that agree: US 4,243,984 claim 2 (text) has the chip fetch the sprites of row Y + 1
    // during row Y for 1 <= Y + 1 <= N, so line 0's during the line before it; TI Data Manual
    // § 2.1.5 p. 2-4 (page image) promises no wait for only 4.3 ms after the interrupt, 67.5
    // lines of the 69. [F] How many CPU slots that line has: the active lines' are used, the only
    // other case of TI's Table 2-2; without pattern fetches the chip may grant more.
    // Settled by: a burst 4 cycles apart on line 261 of a real card.
    static constexpr int kSpritePickCycles = (kCyclesPerFrame * (kTotalScanlines - 1) + kTotalScanlines - 1) / kTotalScanlines;

private:
    // Display mode helpers — write into pixel buffer
    static void renderGraphicsI  (uint32_t* pixels, const Snapshot& s, uint32_t backdrop);
    static void renderGraphicsII (uint32_t* pixels, const Snapshot& s, uint32_t backdrop);
    static void renderText       (uint32_t* pixels, const Snapshot& s, uint32_t backdrop);
    static void renderMulticolor (uint32_t* pixels, const Snapshot& s, uint32_t backdrop);
    static void renderSprites    (uint32_t* pixels, const Snapshot& s);

    // Per-scanline progressive-raster helpers. Read state directly from
    // `vram` and `regs` (LIVE), so mid-frame register / VRAM changes only
    // affect lines crossed *after* the change — silicon-correct rasterisation
    // (cf. sketchs/doc/Programming_TMS9918.md §17 "rainbow demo" use cases).
    void renderActiveLine(int line);
    // Étape 0 — sub-scanline beam/CPU sync. renderLineToTemp rasterises a line
    // into a 256-px temp; commitActiveSegment blits a [xStart,xEnd) slice plus
    // the L/R border beamed with it; renderUpToBeam advances the
    // (beamRenderLine, beamRenderX) cursor to (targetLine, targetX), committing
    // each newly-beamed slice from LIVE state.
    void renderLineToTemp(int line, uint32_t* lineBuf, uint8_t latchR0, uint8_t latchR1);
    void commitActiveSegment(int line, int xStart, int xEnd, const uint32_t* lineBuf);
    void renderUpToBeam(int targetLine, int targetX);
    // Étape 3 — this chip's NTSC raster geometry for the shared BeamClock seam.
    pom2::tms::BeamGeometry beamGeometry() const;
    // Advance no further than the end of the current frame.
    void advanceFrameSlice(int cycles);
    // Étape 1 — run the per-line sprite-status scan up to active line
    // `activeNow` (exclusive), latching 5S/collision/index. No per-frame
    // status reset: F/5S/C are sticky-until-read, as silicon. Shared by
    // advanceFrameSlice and syncSpriteScanToBeam.
    void advanceSpriteScanTo(int activeNow);
    void paintTopBorder();
    void paintBottomBorder();
    // Full-frame repaint of the live framebuffer from the current VRAM + regs.
    // Used after deserialize so a snapshot/rewind restore shows the correct
    // image immediately, even while the emulation is paused (the progressive
    // per-scanline raster only runs while the CPU executes).
    void rebuildFramebufferFromVram();
    // Per-line raw renderers — operate on raw vram + regs pointers so they
    // can be reused between the live progressive path and the legacy
    // snapshot-based renderToBuffer.
    static void renderGfxILineRaw       (int line, uint32_t* lineBuf,
                                         const uint8_t* vram, const uint8_t* regs,
                                         uint16_t vramMask, uint32_t backdrop);
    static void renderGfxIILineRaw      (int line, uint32_t* lineBuf,
                                         const uint8_t* vram, const uint8_t* regs,
                                         uint16_t vramMask, uint32_t backdrop,
                                         bool patColLeak = true);
    // Graphics II pattern-table mask. On the TMS9918A / 9928A / 9929A the
    // colour-table mask bits R3 b0-b4 also mask the pattern table (see the
    // definition); the 91xx and the Toshiba clones do not.
    static uint16_t gfxIIPatternMask(const uint8_t* regs, bool patColLeak);
    static bool     hasPatColLeak(ChipType chip) {
        return chip == ChipType::TMS9918A || chip == ChipType::TMS9929A;
    }
    // The undocumented M3 + (M1 or M2) modes keep Graphics II's per-third
    // pattern selection (see the definition): the R4 a hybrid line reads.
    static uint8_t  hybridLineR4(uint8_t r4, int line, ChipType chip);
    static void renderTextLineRaw       (int line, uint32_t* lineBuf,
                                         const uint8_t* vram, const uint8_t* regs,
                                         uint16_t vramMask, uint32_t backdrop);
    static void renderMulticolorLineRaw (int line, uint32_t* lineBuf,
                                         const uint8_t* vram, const uint8_t* regs,
                                         uint16_t vramMask, uint32_t backdrop);
    // Hybrid M1+M2 (or M1+M2+M3 after the M3-XOR rule) "static
    // vertical bars" glitch — [D] meisei vdp.c:480-488. The chip
    // generates a deterministic 4 px text-color + 2 px backdrop
    // pattern × 40, independent of VRAM contents. POM1 emits this
    // when renderActiveLine's mode-dispatch lands in mode 5.
    static void renderTextBarsLineRaw   (int line, uint32_t* lineBuf,
                                         const uint8_t* regs, uint32_t backdrop);
    static void renderSpritesLineRaw    (int line, uint32_t* lineBuf,
                                         const uint8_t* vram, const uint8_t* regs,
                                         uint16_t vramMask, ChipType chip);
    // The row of sprite `slot` (SAT Y byte `y`) that active line `line`
    // shows, or -1 — the ONE vertical test the renderer and the status scan
    // share. With M3 and R4 b0-b1 not both set (isCloningActive), sprites
    // 8-31 are evaluated through Bug N°8's clone formula instead of the
    // normal one, so clones are drawn, count toward the 4-a-line limit, 5S
    // and collisions, and some real sprites vanish (.cpp).
    static int spriteRow(int line, int slot, uint8_t y, const uint8_t* regs,
                         ChipType chip, int spriteH);

    // Per-scanline sprite scan that updates statusReg sticky bits 5 (collision),
    // 6 (5S) and 0..4 (SAT index of the latched 5th sprite — or, when 5S is
    // not set, the index of the last sprite the chip walked). Bit-pattern
    // based (color=0 sprites still collide). Invoked from advanceCycles
    // every time the simulated raster crosses an active scanline boundary,
    // so collision/5S latch mid-frame (cf. sketchs/doc/Programming_TMS9918.md
    // §12 / §13 / §12 Bug N°5 / N°6 / N°10). `picking`: 5S and the number,
    // one line before the display; else the collision of the line displayed.
    void scanSpritesForLine(int line, bool picking);

    // Legacy 1×/frame scan kept as a VBlank-edge fallback for the case where
    // display was blanked the entire active period (no per-line work happened).
    // Idempotent — repeating the call returns the same statusReg.
    static void scanSpritesForStatus(const uint8_t* vram, const uint8_t* regs,
                                     bool strict, uint8_t& statusOut);
    static uint16_t vramMaskForRegs(const uint8_t* regs, bool strict);
    // Strict mode: move VRAM's 64-byte blocks when R1 bit 7 toggles (.cpp).
    void remapVramForR1Bit7(bool to4k);
    uint16_t liveVramMask() const;

    // Silicon-strict timing: port verbatim of [D] openMSX VDPAccessSlots.cc:89-146
    // @ a0a4f24199 (TMS9918/MSX1 branch). Each scanline holds 1368 VDP ticks; the active
    // table publishes the absolute tick positions where the chip grants the
    // CPU a VRAM slot. A scheduled access fires `pendingDrainCycles` 6502
    // cycles later (nextSlotDelayCycles); a fresh access arriving before then
    // is "too fast": it takes over the pending request (owedIncrements, below) and
    // is tallied by the dropped-write counter exposed via droppedWriteCount().
    //
    // Time conversion: 1 line = 63.7 µs = 1368 ticks (NTSC TMS9918, openMSX
    // `TICKS_PER_LINE`). 1 cycle 6502 ≈ 21 ticks at 1.022727 MHz. Position in
    // the line is derived from frameCycleCounter (no separate counter) plus
    // the access's in-flight cycles: frameCycleCounter stands at the start of
    // the instruction, and the window is judged at the bus access's own cycle
    // (openMSX schedules from the access time). [F] No capture of a real
    // E-Z Color backs the choice of cycle; settled by: a logic-analyser trace
    // of /CSW against the VDP's RAS on a card, two accesses closer than D28.
    // Tiny pointer+size view into a slot-tick array. C++17 stand-in for the
    // C++20 `std::span<const int16_t>` openMSX uses; semantics match (data + size,
    // forward-iterable, back() = last element).
    struct SlotSpan {
        const int16_t* data;
        std::size_t    size;
        const int16_t* begin() const { return data; }
        const int16_t* end()   const { return data + size; }
        int16_t        back()  const { return data[size - 1]; }
    };

    // What a scheduled VRAM access slot will do when it fires — Read or
    // Write, exactly openMSX. ($CC01 control writes are internal latches on
    // silicon, never slot-scheduled; the old POM1-only "Barrier" kind that
    // gated them was removed juillet 2026 — a dropped control byte desynced
    // the emulated flip-flop from the real chip's.)
    enum class PendingKind : uint8_t { None, Read, Write };

    bool canAcceptAccess() const;
    // Cycles from now to the next free VRAM access slot of the current zone
    // (D28 prep + slot-table lookup; openMSX `getAccessSlot(time, D28)` for
    // MSX1). NO artificial floor — pure slot-table timing, as openMSX.
    // `inFlight` places "now" that many cycles past frameCycleCounter.
    int  nextSlotDelayCycles(int inFlight = 0) const;
    // Schedule a deferred CPU↔VRAM access (openMSX `scheduleCpuVramAccess`)
    // from `inFlight` cycles into the current instruction: the countdown
    // includes them, since advanceCycles() drains the whole instruction.
    void beginPendingAccess(PendingKind kind, int inFlight = 0);
    // A pending access whose slot falls at or before `inFlight` cycles into
    // the current instruction has fired by the time the CPU's access lands.
    void fireDueAccess(int inFlight);
    // Run the deferred access when its slot fires (openMSX `executeCpuVramAccess`).
    void executeCpuVramAccess();
    SlotSpan selectSlotTable(int inFlight = 0) const;
    SlotTableId activeSlotTableId() const;
    // Record a dropped (== too-fast, openMSX `tooFastCallback`) access into
    // dropStats and emit a stderr trace line. `port` is 'D' for $CC00 data
    // writes, 'r' for a data-port read / read-setup prefetch overwrite.
    // ('C' control drops no longer occur — control writes are internal
    // latches on silicon and are never gated; the writeCtrl counter is kept
    // for ABI stability and stays 0.) Bumps droppedWrites + histograms.
    void noteDroppedAccess(char port, uint8_t value);

private:
    std::array<uint8_t, 0x4000> vram{};
    std::array<uint8_t, 8>      regs{};
    uint8_t statusReg       = 0;
    uint8_t controlLatch    = 0;
    bool    latchIsSecond   = false;  // true = next write is the 2nd byte
    uint16_t vramAddr       = 0;
    uint8_t readAheadBuffer = 0;   // == openMSX `cpuVramData`: shared read-result / pending-write byte
    int frameCycleCounter   = 0;

    // ── openMSX-faithful deferred CPU↔VRAM access (src/video/VDP.cc) ──────────
    // A CPU access to $CC00 (or a $CC01 read-address-setup prefetch) is NOT
    // executed immediately: it is scheduled to the next VRAM access slot and
    // run later by executeCpuVramAccess(). `pendingCpuAccess` mirrors openMSX's
    // flag; `pendingKind` records what the scheduled slot will do. If a new
    // access arrives while one is still pending it is "too fast": the slot
    // fires once, for the newer request (owedIncrements below).
    // `pendingDrainCycles` counts down to the scheduled slot. It outlasts
    // the instruction, so a snapshot carries it (`appendState`).
    bool        pendingCpuAccess = false;
    PendingKind pendingKind      = PendingKind::None;
    // Accesses the waiting slot has absorbed: the pointer advances for them too, so a too-fast
    // stream loses bytes but stays in step. [A] second-hand, araubi's runs on real machines, Graphics II,
    // display on (openMSX doc/internal/tms99x8-too-fast-writes/README.md @ 8580ee336583, published
    // 2026-12-19; two photos read):
    //   writes, `vramtest4.asm`, HX-21 (TMS9928A), 2026-11-21: 108 / 97 bytes wrong in 1024 at 24
    //     T-states, 89 / 78 at 25, none at 27, the later bytes in place (`00 01 03 EE 04 05`);
    //   reads, `vramtest5.asm`, HX-10D (TMS9918A): 26 to 32 wrong at 25 T, in step again after each;
    //     nearly all wrong, out of step, at 18 and 23 T; none at 26. So a read that overtakes one
    //     not yet about to be served replaces it, else both count. "About to be": his fit is 20
    //     VDP ticks before the slot; here, the last cycle (21 ticks).
    // [F] A write and a read mixed; the write that lands just after the slot and still changes the
    // previous byte (a third of a cycle: below this model's step) is not modelled.
    int  owedIncrements = 0;
    void oweIncrement() { if (owedIncrements < 31) ++owedIncrements; }   // 5 bits in appendState
    int  pendingDrainCycles = 0;   // cycles until the pending access fires (0 = none)

    // Per-scanline sprite-scan progress. -1 = nothing scanned this frame;
    // 0..192 = highest scanline covered (192 means VBlank reached). Reset
    // at frame rollover. Drives the per-line invocation of scanSpritesForLine.
    int  lastScanlineProcessed = -1;

    // Persistent 288×216 RGBA framebuffer rendered line-by-line as the
    // emulated raster crosses scanlines (silicon-correct progressive
    // raster). The Snapshot publisher copies this verbatim into Snapshot
    // ::framebuffer so the UI thread renders without any per-snapshot work.
    std::array<uint32_t, kFullWidth * kFullHeight> framebuffer{};
    // Tracks the last scanline rendered into framebuffer this frame.
    // Same semantics as lastScanlineProcessed but for the renderer.
    int lastScanlineRendered = -1;
    // Étape 0 — sub-scanline render cursor. beamRenderLine ∈ [0,192] is the
    // active line currently being committed; beamRenderX ∈ [0,256] the column
    // committed on it. Lines below beamRenderLine are fully committed. Reset at
    // frame rollover. Transient (not serialized — the framebuffer is rebuilt on
    // load), as are the once-per-frame border guards below.
    int  beamRenderLine = 0;
    int  beamRenderX    = 0;
    bool topBorderPainted    = false;
    bool bottomBorderPainted = false;
    // Étape 2 — mode + blank bits latched at the start of the current render
    // line. R0 M3 / R1 M1/M2/blank splits are "seamless" (the chip defers them
    // to the next line); table bases + R7 stay immediate (read live).
    uint8_t lineLatchR0 = 0;
    uint8_t lineLatchR1 = 0;
    bool siliconStrictMode  = false;
    // See setVramNoiseOnReset(). Default OFF — preserves the MSX1 bistable
    // power-on pattern that the test suite + recorded snapshots expect.
    bool vramNoiseOnReset   = false;
    // See setFrameFlagHostile(). Default OFF. Suppresses the F-flag set at
    // VBlank entry so an unbounded status poll never sees it.
    bool frameFlagHostile   = false;
    // syncFrameFlagToBeam raised F for the crossing advanceCycles has not
    // reached yet. Transient (one instruction), not serialized.
    bool frameFlagEarly     = false;
    // The P-LAB card wires /INT → 6502 /IRQ (trace verified on real hardware
    // by Parmigiani); canonical software still polls $CC01 instead of using it.
    // Default = true (stock P-LAB wiring). Set false via setIrqStrapped() to
    // model a hypothetical un-wired card.
    bool irqStrapped        = true;
    uint64_t droppedWrites  = 0;      // cumulative count of VDP writes dropped by siliconStrictMode
    int      droppedWriteTraceCount = 0; // first N drops trace to stderr (debug)
    DropDiagnostics dropStats{};      // per-PC / per-port / per-table histograms
    uint16_t lastAccessPc   = 0;      // CPU PC at the most recent VDP-port access (set by EzColorCard, writes only)
    bool snapshotDirty = true;        // skip the 16 KB VRAM + regs copy when nothing changed since last publish
    ChipType chipType = ChipType::TMS9918A;  // see setChipType — affects sprite cloning

    // Slot-table model constants (openMSX-aligned).
    // TICKS_PER_LINE = 1368 NTSC (openMSX VDP::TICKS_PER_LINE).
    // D28 = 28-tick prep delay between CPU-side request and chip latch:
    // [D] openMSX Delta::CPU_28 (VDPAccessSlots.hh:22 @ a0a4f24199), 28 ticks
    // of 21.477 MHz = 1.30 µs — not TI's ~2 µs (Table 2-2, below).
    // 21 = round(1368 / 65) ≈ VDP ticks per 6502 cycle at 1.022727 MHz.
    static constexpr int kVdpTicksPerLine    = 1368;
    static constexpr int kVdpTicksPerCpuCycle = 21;
    static constexpr int kVdpDeltaD28Ticks   = 28;
    // Étape 0 — active-display horizontal window, used to map a within-line
    // VDP tick to an active pixel column [0,256) for sub-scanline beam
    // catch-up. kActiveLeftTick = openMSX getLeftSprites (gfx) — the tick where
    // the visible area begins; 4 ticks/pixel (1024 ticks across 256 px).
    static constexpr int kActiveLeftTick = 258;   // = kLeftSpritesGfx (inHBlank)
    static constexpr int kTicksPerPixel  = 4;     // 1024 active ticks / 256 px
    // RETIRED active-display floor (kept only for reference). POM1 used to add
    // a 9c Graphics I/II minimum on top of the slot table, arguing the TI
    // datasheet ~8 µs rule (ceil(8.18)=9) better matched real DRAM settling
    // than openMSX's shorter D28. Decision (June 2026): the [D] openMSX slot
    // table is followed, so the floor is removed and nextSlotDelayCycles()
    // uses pure slot-table + D28 timing; the constant is applied nowhere.
    // [B] TI Data Manual § 2.1.5 Table 2-2 p. 2-4 (page image): ~2 µs set-up,
    // then a wait for a window of ≤ 1.1 µs Text, ≤ 5.95 µs Graphics I/II,
    // ≤ 1.5 µs Multicolor, 0 blanked or in the 4300 µs after INT. [D] openMSX's
    // set-up is CPU_28 = 1.30 µs, an MSX1 measurement tuned on Chase HQ
    // (VDP.cc:985-1013 @ a0a4f24199). So 8 cycles is safe in openMSX's model;
    // a program for the real card leaves 9 (8.8 µs; 8 = 7.8 µs, under TI's
    // 2 + 5.95 µs worst case). [A] second-hand, araubi's vramtest4 / vramtest5 (source and dates
    // at owedIncrements): in Graphics II writes fail at 25 T-states, not at 27 (TMS9928A); reads at
    // 25, not at 26 and 28 (TMS9918A). 8 cycles = 28.0 T are safe, 7 = 24.5 T are not. An ML-FX1
    // lost 2 to 5 reads in 1024 at 26 T.
    static constexpr int kMinActiveDrainCycles = 9;   // unused — see note above

};

// Graphics II's pattern table on the TMS9918A: R4 b0-b1 mask the screen
// third, AND R3 b0-b4 — the colour table's own mask bits — mask the
// character number's top five bits. [B] TI Data Manual § 2.2.1 / Table 2-1
// only asks for R3 = $7F|$FF and R4 = 3|7 (all ones), which hides it; [D]
// MAME tms9928a.cpp update_table_masks @ dc524e15 (`m_99` → the colour mask
// leaks into the pattern mask; «on 91xx family, the colour table mask
// doesn't affect the pattern table mask») and openMSX VDP.cc
// updatePatternBase @ dc7fbd29 (VM_PALCOL_MIRRORING on TMS99X8A / 9929A,
// not on TMS91x8 / 9129 / the Toshibas), whose comment cites a capture of
// real hardware (youtube XJljSJqzDR0) — [A] second-hand. Until 2026-11-28
// POM2 masked with R4 alone (bug hunt 2026-11-28).
inline uint16_t TMS9918::gfxIIPatternMask(const uint8_t* regs, bool patColLeak)
{
    const uint16_t third = (uint16_t)(regs[4] & 0x03) << 11;
    return patColLeak ? static_cast<uint16_t>(third | ((uint16_t)(regs[3] & 0x1F) << 6) | 0x003F)
                      : static_cast<uint16_t>(third | 0x07FF);
}

// M3 with M1 (text) or M2 (multicolour): the chip clears M3 for the mode but
// NOT for the pattern address — Graphics II's per-third selection stays:
// pattern base = R4 b2 | (the line's third AND R4 b0-b1). [D] meisei vdp.c
// :440-444 (`pg=(line<<5&pg)|(pg&0x2000)` before `mode^=2`, and
// the Toshibas without the mask: `pg|=0x1800`), openMSX CharacterConverter
// renderText1Q / renderMultiQ @ dc7fbd29, MAME tms9928a.cpp cases 3 and 6
// @ dc524e15 (`+ ((y >> 6) << 8)`) — three readings that agree. Until
// 2026-11-28 POM2 dropped the third and read every line from R4's first
// table (bug hunt 2026-11-28). Returned as the R4 a raw line renderer reads,
// so the text and multicolour painters stay as they are.
inline uint8_t TMS9918::hybridLineR4(uint8_t r4, int line, ChipType chip)
{
    const bool toshiba = chip == ChipType::T7937A || chip == ChipType::T6950;
    const uint8_t mask = toshiba ? uint8_t{0x03} : static_cast<uint8_t>(r4 & 0x03);
    return static_cast<uint8_t>((r4 & 0x04) | ((line >> 6) & mask));
}

inline void TMS9918::syncFrameFlagToBeam(int inFlightCycles)
{
    if (frameFlagHostile || frameFlagEarly || frameCycleCounter >= kFrameFlagCycles) return;
    if (frameCycleCounter + (inFlightCycles > 0 ? inFlightCycles : 0) < kFrameFlagCycles) return;
    statusReg |= 0x80;   // advanceFrameSlice skips this acknowledged edge
    frameFlagEarly = true;
}

#endif // TMS9918_H
