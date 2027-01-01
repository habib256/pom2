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

// ZipChip — Zip Technologies' Zip Chip, the 6502-socket accelerator.
// [B] ZIP Technology, *ZIP CHIP Instruction Manual* (1987), Table 2 pp. 18-20
//     and the register descriptions pp. 20-24 (asimov `hardware/accelerators/
//     zip_instruction_manual.pdf`; PDF text layer, OCR-quality, the pages
//     cited for bits 5/6 and the annunciators read on the page image by the
//     2026-12-10 research pass) — $C05A $A5 lock / four $5A unlock / any other
//     value while unlocked = indefinite synchronous sequence; $C05B write
//     enables; $C05C bit 0 speaker, bits 1-7 slots; $C05E write bit 7 =
//     "Disable and Reset Delay"; $C05F bit 7 = LC cache off, bit 6 = paddle
//     delay. Where the manual and MAME part, the manual wins and says so.
// The rest as MAME models it in `src/mame/apple/apple2e.cpp` (the "4 MHz Zip Chip" CPU
// type of `apple2_sysconfig_accel`, :3739-3749 — the same code that runs
// the //c Plus's licensed built-in Zip). Every bare line number in this file
// and in ZipChip.cpp is [D] tag mame0289 (re-pinned 2026-12-22 on the fetched
// file; they used to mix master `b2a182f0b7` and mame0289). A cite at
// another revision names it.
//
// ─── Register interface ($C05A-$C05F) ───────────────────────────────────
//
// Writes (apple2e.cpp:2512-2598, write side of c000_w):
//   $C05A  $5A ×4 in a row     unlock. Any OTHER write between the four
//                              cancels (MAME installs a write tap on the
//                              whole address space, :2520-2541)
//          $A5                 lock
//          anything else       (unlocked) disable acceleration
//   $C05B  any                 (unlocked) enable acceleration
//   $C05C  slot/speaker mask   (unlocked) bit n = slow down on slot n's
//                              $C0nX, bit 0 = slow down on the speaker
//   $C05D  speed               (unlocked) the set speed, § Speed register
//                              below. NOT MAME's: [D] c000_w has no
//                              `case 0x5d` (apple2e.cpp:2404-2648), the
//                              write only reaches do_io
//   $C05E  bit 7               (unlocked) 1 = disable the slow-down delays
//   $C05F  game I/O flags      (unlocked) bit 6 = paddle delay
//   A write also reaches the motherboard, so AN0-AN3 keep their meaning,
//   but for one case. [B] The manual, p. 24: "When ZIP CHIP registers are
//   accessed with ZIP CHIP unlocked, the Annunciators and Double HIRES
//   switches are not affected provided that the code accessing the ZIP CHIP
//   registers is executing entirely from cache. When unlocking the ZIP CHIP,
//   the first four writes to $C05A do affect Annunciator 2." MAME sends every
//   write on ([D] `do_io(offset)` on each), and POM2 did until 2027-01-01.
//   staysInChip, for the reads too ("accessed"): the code is in the cache
//   when the same instruction has already run UNLOCKED, with the chip on and
//   outside a slow window (ZIP.MANUAL: "all Reads come from the Apple" in
//   one); a first pass, a disabled chip and a locked one reach the board, and
//   so does code at $D000-$FFFF while $C05F bit 7 turns language card caching
//   off ([F] the ROM there too). Only $C05A-$C05F: the page's NOTE names them,
//   not $C058/$C059, whose writes always act.
//   [F] An approximation: POM2 keeps the addresses of 32 such instructions, by
//   address modulo 32, not a cache. Code evicted by other code is judged
//   wrong, and so is the outline the manual recommends (pp. 24-25): it READS
//   its register code once ("Cache the altering code"), then runs it once,
//   "completely from cache" — here that one run still moves the switches.
//   Seeing it takes a model of every read. [F] Nor is it known that code in
//   $C100-$CFFF is cached: US patent 4,794,523 leaves the slots' addresses
//   out, the IIc Technical Reference (ch. 11, App. H) has the //c Plus cache
//   some ports' code. Settled by: a real
//   Zip with AN3 on a scope, a loop and a straight run writing $C05E unlocked.
//   The //c Plus's soldered chip is left out:
//   [B] Apple IIc Technical Reference, App. H (IIc Plus accelerator) p. 626
//   (text layer): "Executing a CGGA command changes the state of the DHiRes
//   switch". That is a firmware call (JSR $C7C7, p. 627) and DHiRes alone: [F]
//   that raw unlocked writes reach the board there is POM2's reading of it.
//
// Reads while UNLOCKED (apple2e.cpp:2186-2233): $C058 = $C0, $C059 = $20,
// $C05A = $C05D = $C05F = $00, $C05B = status (bit 7 PH0/1024 tap, bit 5
// LC caching disabled, bit 4 Zip disabled, bit 3 delay active, bits 0-1 cache
// size = 64 KB; bit 6 "cache updated by data read" reads 0, no cache is
// modelled), $C05C = the slot/speaker mask, $C05E = a STATEREG-like
// paging summary. The annunciator side effect of the read is SKIPPED when
// unlocked AND fast ("executes from cache", which MAME approximates by
// m_accel_fast; :2186-2195) for $C058/$C059 and the soldered chip; for the
// other six on a socket Zip, by staysInChip. Locked, $C058-$C05F are plain annunciators.
// [A by report] $C05D reads $00 whatever was written: ZIPTEST test 11 wants
// it over 128 reads. [B] ZIP.MANUAL Table 2 lists it as "Write" only.
//
// ─── Sources ────────────────────────────────────────────────────────────
//
// ZIP.MANUAL: [B] Zip Technology's own electronic manual, a text file on "Zip
//   Chip II Utilities v1 DOS 3.3.dsk" (TECH.DETAILS on the v2 disk),
//   mirrors.apple2.org.za, Interface Cards/Accelerators/Zip Chip Model 8000.
// ZIPTEST: [A by report] arekkusu42's test disk (MAME PRs #15387 and #15464,
//   2026-05/06), "written by verifying against hardware behavior" on a //c+
//   (T. Greene, D. Schmidt) and a //e Platinum with an 8 MHz Zip Chip
//   (T. Greene); read here as a disassembly. Not a 4 MHz Zip 4000.
//
// ─── Speed register $C05D ───────────────────────────────────────────────
//
// [B] ZIP CHIP Instruction Manual, Table 2 p. 19 and Table 3 p. 23, read on
//     the page images (PDF pp. 12 and 14 at 200 and 300 dpi; the text layer
//     agrees digit for digit). Table 2: "$C05D Write — Set System Speed:
//     bit 0 unused, bit 1 unused, bit 2 Clk2/3, bit 3 Clk3/4, bit 4 Clk4/5,
//     bit 5 Clk5/6, bit 6 Clk/2, bit 7 Clk/4. NOTE: bit 6 and bit 7 Yield
//     Clk/3." Clk is 4 MHz (Table 3, row 000000XX), the chip's own clock
//     (Table 1 p. 18: a 16.00 MHz clock inside the chip), so the speeds are
//     absolute: 1.0000 MHz is a little BELOW the Apple's 1.0227 / 1.0156.
//     Table 3, as printed (bits 7..0, X = don't care):
//
//       000000XX 4.0000   010000XX 2.0000   100000XX  (no row)   110000XX 1.3333
//       000001XX 2.6667   010001XX 1.3333   100001XX  0.6667     110001XX 0.8889
//       00001XXX 3.0000   01001XXX 1.5000   10001XXX  0.7500     11001XXX 1.0000
//       0001XXXX 3.2000   0101XXXX 1.6000   1001XXXX  0.8000     1101XXXX 1.0667
//       001XXXXX 3.3333   011XXXXX 1.6667   101XXXXX  0.8333     111XXXXX 1.1111
//
//     POM2 computes the speed from Table 2's bits: 4 MHz / D x F, D = 1, 2,
//     4, 3 for bits 7-6 = 00, 01, 10, 11, and F from the HIGHEST of bits 5-2
//     that is set (none 1, bit 2 2/3, bit 3 3/4, bit 4 4/5, bit 5 5/6; Table
//     3's X columns are what says a higher bit masks the lower ones). All 19
//     printed rows are that product rounded to four places (pinned zip_chip).
// [B] $80-$83 = 1.0000 MHz: ZIP.MANUAL's Table 3 prints the row the paper
//     Table 3 leaves out, "1 0 0 0 0 0 X X    1.0000". That makes the twenty
//     settings both texts announce, 18 distinct speeds.
// [B] Gated like the other registers: p. 20, $C05A "allows access to all
//     other ZIP CHIP registers. This is done through the Lock/Unlock
//     feature." A locked $C05D write reaches only the motherboard (AN2).
// [B] p. 23 NOTE: "These speeds are for cache reads and writes only. Apple
//     accesses will still be at normal Apple speed." No cache is modelled
//     (as for the 4 MHz before): every cycle runs at the set speed, which
//     is the manual's own figure for "a program [that] can run totally
//     within cache memory". p. 17 (page image): on a cache miss the chip
//     "slows down to normal Apple speed (1 megahertz)". So a program that
//     misses the cache runs SLOWER on the real chip than here when the set
//     speed is above the Apple's, and FASTER when it is below (0.6667 MHz
//     cached, 1.02 MHz for every Apple access).
// [B] The range, p. 17 (page image): cached data is accessed "at system
//     speed (.666 to 4.0 megahertz)" — Table 3's lowest and highest rows.
// [B] Reset: the manual, p. 15, says "A configure once set will remain in
//     effect until the next power off or CTRL - OPEN APPLE - RESET." POM2
//     clears $C05D to $00 (4.0000 MHz) on every RESET, with the other
//     registers, as MAME's accel_reset does for those (:1493-1511). p. 16
//     (page image), of CTRL - OPEN APPLE - RESET with the space bar held:
//     "The ZIP CHIP options set with Configure will remain in effect" — so
//     that reset at least keeps them, against p. 15's sentence. A plain
//     RESET that keeps the configuration on a real chip would make POM2 wrong
//     for all the registers, not this one only (open item; no change here).
//     [B] The v3 manual p. 16 (page image) reads the other way: "Pressing the
//     <SPACE> bar during any reset directs the ZIP CHIP not to reset its
//     configuration to the default configuration" — without Space, a reset
//     restores the defaults, as POM2 does. That manual covers the 4 MHz ZIP
//     CHIP II-4 (Model 4000) as well as the II-8 (its guarantee page, page image
//     of asimov 8MHZ_ZIPCHIP.pdf), and its p. 15 repeats the 1987 sentence, so
//     both readings stand in one manual. The 1987 chip may differ.
//     [A by report] MAME PR #15464 (hardware, § Sources): reset is "always
//     restoring default register state on a //e or //c configured with Zip
//     Chip". [F] The 4 MHz Zip 4000 itself was not measured.
// [C] The //c Plus ROM writes $C05D once, `STZ $C05D` at $FE71 (bank 1, its
//     reset path $FE54-$FE76): $00 = 4.0000 MHz, so the //c Plus still runs
//     at 4 MHz after reset. [A by report] Its CGGA has the other speeds: M.
//     Caret's commented listing of that ROM (gist.github.com/mgcaret/
//     022bd0bb3ee71f28429972523556416e, 2017) says "the ZIP chip 2.0 software
//     has no problems detecting and configuring the IIc Plus accelerator" and
//     lists the "clock scaler" as "present in the hardware but unused". [F]
//     The speed of each value there, not published. Same decode here.
//
// ─── Speed and slow-downs ───────────────────────────────────────────────
//
// Enabled = the $C05D speed (4 MHz from reset; MAME `m_accel_speed =
// 4000000`, :1289, and no other), stock when disabled
// (accel_update_speed, :1481-1491). Temporary stock-speed windows
// (accel_temp_delay, :1513-1521): 52 ms after a $C0nX access to a slot
// whose mask bit is set (accel_slot, :1531-1535, called from c080_r/w
// :2848/:2885), 5 ms after a speaker toggle if mask bit 0 is set (:1880),
// 5 ms after PTRIG $C070 if game-I/O bit 6 is set (:2010). Reset
// (accel_reset, :1493-1511): locked, mask $E4
// (slots 7, 6, 5, 2), game-I/O $40, delays enabled, and fast iff "Bootup
// speed" says so; POM2 adds $C05D = $00. [B] The defaults the manuals print
// are the same mask and game-I/O byte: "Slots Fast 1,3 and 4", "Paddles
// Normal", "Speaker Fast", "System Speed 4.0 megahertz" (1987 p. 11, v3 p. 11;
// page images).
// A window runs at the STOCK clock whatever $C05D says, below it as well as
// above: [B] manual p. 21, during the slot delay "all Reads come from the
// Apple to keep the computer at Normal speed. (1.0204 megahertz)"; and p. 17
// (page image), "A synchronous sequence consists of setting the system
// speed to normal Apple speed (1.0204 megahertz) for a specific time
// period." So a
// chip set to 0.6667 MHz runs FASTER inside a window. (The FASTChip keeps a
// speed below stock there, FastChip.cpp: its manual says nothing; this one
// names the speed.) [F] Whether a real Zip set below 1 MHz really does.
// Settled by: timing a loop around a speaker click at $C05D = $84.
//
// ─── POM2 divergences, stated ───────────────────────────────────────────
//
// * ANY write between the four $5A cancels the unlock, the stack's included.
//   [B] ZIP.MANUAL (§ Sources): "Any other program write instruction coming
//   between the first four $5A writes will invalidate the unlock."
//   [A by report] ZIPTEST test 5, steps 10-11: a STA to RAM or a JSR/RTS in
//   the middle leaves the chip locked. [D] MAME :2519-2541, the same.
// * The multiplier is read at each CPU slice, and a change of speed ends the
//   slice (Memory::requestSliceEnd), as for the TransWarp.
// * The "Bootup speed" default is FAST here (MAME's config defaults to
//   Standard). MAME says the real chip's own firmware decides at power-up
//   from the Esc/space keys and that its config is an approximation (:1503-
//   1504); the chip boots accelerated unless told otherwise, and a user who
//   installs one expects it to accelerate. `setBootFast(false)` gives MAME's
//   default.
// * $C05B bit 5 is "language card caching disabled" ($C05F bit 7).
//   [B] ZIP.MANUAL, Table 2 and prose. [A by report] ZIPTEST test 7: it
//   follows $C05F bit 7 and no bit of $C05B follows bit 6. [B] The 1987
//   PAPER manual, p. 22 and Table 2 p. 19, makes it the paddle delay: that
//   is wrong — MAME PR #15464, on hardware ("the paper manual is wrong (the
//   electronic manual included on the Zip Chip Utilities disk is correct.)").
// * $C05D sets the speed (§ Speed register), where MAME ignores the write
//   and always runs at 4 MHz ([D] apple2e.cpp:1289, 2512-2598).
//   The manual's Tables 2 and 3 are primary documents and agree with each
//   other; MAME gives no source for leaving the register out.
//
// ─── Machines ───────────────────────────────────────────────────────────
//
// Decoded on the Apple ][ and ][+, on //e-class machines with slots, on the
// plain //c, and seated by the //c Plus profile as its built-in accelerator
// (EmulationController::installSocketAccelerator; Memory::activeAccel gates
// them, the ][ arm through fitsAppleII, the //c arm through fitsAppleIIc).
// The plain //c (2026-12-22): [B] 1987 manual pp. 9-11 (text layer, the
// installation in a //c: "the 6502 or 65C02 CPU chip ... between rows 18
// and 19 on column E"; p. 11, "Pressing the keys CTRL- OPEN APPLE- RESET on
// Apple //e and //c will also startup"); v2/v3, "A NOTE FOR APPLE //c
// OWNERS: Apple //c users are never required to use the configuration
// software" (text layer). Its registers sit where the //c's IOU decodes
// $C058-$C05F (DisXY/EnbXY, DisVBL/EnVBL, the X0/Y0 edges with IOUDIS off;
// reserved, and DHIRES at $C05E/F, with it on — Memory.cpp softSwitchAccess,
// [D] MAME apple2e.cpp:1811-1850 @ mame0289 quoting the IIc Technical
// Reference). The manual's rule is the address's, not the machine's
// (p. 24): locked, every access is the motherboard's; the four unlocking
// $5A writes to $C05A "do affect" it — on a //c with IOUDIS off that is
// DisVBL, so a program that unlocks the chip there turns the VBL interrupt
// off as the real one would, and an `STA $C05B` that enables the chip is
// EnVBL as well on its first pass (staysInChip, above).
// The //c Plus runs the same model on the same IOU (its CGGA), so nothing
// //c-specific is added. [F] No report of a Zip measured in a //c was
// found; settled by the unlock sequence run on a real //c with a Zip,
// mouse firmware active, VBL interrupt watched.
// [B] ZIP CHIP Instruction Manual (1987), p. 1 (page image): "a speed-up card
//     on a chip for the Apple // Plus, Apple //e and the Apple //c computers";
//     p. 5, "Installing the ZIP CHIP in an Apple // Plus": the CPU "is located
//     on the motherboard on row H, columns 6 through 9".
// [B] The later manual for the ZIP CHIP II (asimov `documentation/hardware/
//     accelerators/Zip Chip Instruction Manual v3.pdf`, page images): cover,
//     "The fastest accelerator for the Apple II, II+, IIe and IIc Computers";
//     p. 5, "Installing the ZIP CHIP in an Apple II(+) Plus".
// [D] MAME's ][ / ][+ driver (apple2.cpp @ mame0289) has no accelerator at
//     all: the Zip is modelled only in apple2e.cpp. No grade A: no report of
//     a Zip Chip measured on a real ][+ was found.
// The chip IS the CPU ([B] 1987 Table 1 p. 18, "65C02 Processor Chip"; v3
// p. 1, "Your computer sees the ZIP CHIP as a standard 65C02
// microprocessor"), so on a ][, a ][+ and an unenhanced //e the program runs
// 65C02 code while the chip is decoded — disabled or not, it is the part in
// the socket (runsOwn65C02, Memory::syncSocketCpu, M6502::setSocketCmos).
// The machine's own CPU setting is untouched. Every reset resets the chip on
// these machines as on a //e (Memory::resetSoftSwitchesWarm): [B] v3 p. 16,
// "Pressing the <SPACE> bar during any reset directs the ZIP CHIP not to
// reset its configuration to the default configuration". POM2 does not model
// the Space key there: every reset takes the defaults.
//
// Open on a ][ / ][+, each with what would settle it:
// [F] $C05E bits 4-7 read 0 (no //e paging switches; Memory::zipStateByte).
//     Whether the chip's own decoder latches $C000-$C00B writes there: STA
//     $C001/$C003/$C005/$C009, then an unlocked $C05E read, on a real ][+.
// [F] The chip's start-up firmware reads keys (Esc, Space, Open-Apple) that a
//     ][+ partly lacks: it has no Open-Apple key, and the 1987 manual p. 11
//     names CTRL - OPEN APPLE - RESET "on Apple //e and //c" only. A hint
//     only, for another product: the Rocket Chip's manual (1988, p. 10, text
//     layer) says "Any Apple II or II Plus without a paddle/joystick attached
//     will cold boot every time that CTL-RESET is hit", its firmware taking
//     the paddle button for Open-Apple. POM2 models no reset firmware (Esc at
//     power-up = `setBootFast(false)`). Settled by Ctrl-Reset on a real ][+
//     with a Zip, with and without a joystick.
// [F] Whether a 48K ][ / ][+ without a language card takes the chip. POM2's
//     ][ and ][+ always have one (MemoryLanguageCard.cpp), so $C05E bits 0-1
//     always mean something. Settled by a real 48K ][+.
// [B] Documented hazard POM2 does not reproduce: no cache is modelled, so a
//     ][+ with a Saturn, Titan or Legend RAM card, or a DMA card (the Z80
//     SoftCard), runs under POM2's Zip as if configured. The real chip needs
//     configuring: v3 p. 2 (text layer), "Apple II + with a Titan 128K RAM
//     card / Apple II + with a Legend 32K RAM card"; 1987 p. 15 (text
//     layer), NOT CACHED "is used only when you have bank switched memory
//     cards in slots other than the Apple auxiliary slot"; 1987 p. 1 (page
//     image), "except some of those that use Direct Memory Access [DMA]".
// [F] $C05B bits 0-1 read 11 (64K), as MAME has it (:2207-2208). [B] 1987 Table 1
//     p. 18 lists "8k TAG Cache" and "8k DATA Cache", and Table 2 p. 18 codes
//     8K as 00 (page image). Not changed: which size a given chip reports is
//     not known. Settled by an unlocked $C05B read on a real Zip Chip.

#ifndef POM2_ZIP_CHIP_H
#define POM2_ZIP_CHIP_H

#include "CpuSocketAccelerator.h"
#include "CpuClock.h"

#include <array>

namespace pom2 {

class ZipChip final : public CpuSocketAccelerator
{
public:
    /// Clk, the speed of $C05D = $00 ([B] Table 3; [D] :1289).
    static constexpr double  kFastHz        = 4000000.0;
    static constexpr uint8_t kResetSpeed    = 0x00;        // 4.0000 MHz
    // The //c Plus ROM writes its own mask at reset: [C] bank 1 $FDAC loads
    // X = $67 from $FE8A when $CE00/$CE01 do not hold $33/$55 (else the value
    // saved at $CE02), $FE5B stores it in $C05C (speaker, slots 1, 2, 5, 6),
    // and $C05F gets $40; [B] IIc Tech. Ref. App. H p. 626 (text layer) lists
    // the same ports, the speaker and the paddles at 1.023 MHz.
    static constexpr uint8_t kResetSlotSpk  = 0xE4;        // :1499; [A by report] ZIPTEST line 140
    static constexpr uint8_t kResetGameIo   = 0x40;        // :1500
    // [B] manual p. 21 — a slot $C0nX access: "a 52 to 54 millisecond
    // period" at Apple speed; speaker or paddle: "a delay of 5 milliseconds".
    // [A by report] ZIPTEST: 51-55 ms and 5-7 ms; none on $Cnxx or $C800.
    // [B] The //c Plus: Apple IIc Technical Reference, 2nd ed., p. 330 (page
    // image): about 50 ms at 1.023 MHz after the last access to $C0nX of port 1,
    // 2, 5 or 6, about 5 ms after the speaker or a paddle.
    static constexpr int     kSlotDelayMs   = 52;          // :1534
    static constexpr int     kShortDelayMs  = 5;           // :1880, :2010

    ReadResult ioRead(uint8_t low, uint64_t now, uint8_t stateByte, uint64_t stockNow) override;
    void   ioWrite(uint8_t low, uint8_t value, uint64_t now) override;
    double cpuSpeedMultiplier(uint64_t now) const override;
    uint64_t stockCyclesBetween(uint64_t from, uint64_t to) const override;
    /// The window's end whether or not the chip is enabled: a `$C05B`
    /// written inside a window opened while it was disabled makes no change
    /// of speed at that instruction (1.0 before and after), so nothing else
    /// ended the slice where the speed came back — it came back wherever the
    /// host's tick fell (bug hunt 2026-12-17). A slice ended for nothing costs
    /// nothing.
    uint64_t speedChangeAt(uint64_t now) const override
    { return now < slowUntil_ ? slowUntil_ : kNoChange; }
    bool   staysInChip(uint8_t low, uint64_t now, uint16_t pc) override;
    bool   unlockUnderWay() const override { return stage_ != 0; }
    void   cancelUnlock() override { stage_ = 0; }
    void   onReset(uint64_t now) override;
    /// [B] Sold for the Apple // Plus (1987 manual p. 1, p. 5; v3 cover, p. 5).
    bool   fitsAppleII() const override { return true; }
    /// [B] Sold for the Apple //c (1987 manual pp. 9-11, v3 pp. 9-10:
    /// "Installing the ZIP CHIP in an Apple //c"; § Machines).
    bool   fitsAppleIIc() const override { return true; }
    /// [B] "65C02 Processor Chip (rated to 4.0 megahertz)" inside the chip
    /// (1987 Table 1 p. 18); v3 p. 1, "Your computer sees the ZIP CHIP as a
    /// standard 65C02 microprocessor". The //c Plus's CGGA drives the
    /// board's own 65C02, which that machine already has.
    bool   runsOwn65C02() const override { return !soldered_; }
    void   appendSnapshotState(std::vector<uint8_t>& out) const override;
    bool   loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// A slow-down past one second of stock time is no window this chip
    /// opens (its longest is tens of milliseconds): it ends now.
    void   boundRestoredDeadline(uint64_t now) override
    {
        if (slowUntil_ > now + static_cast<uint64_t>(stockHz_)) slowUntil_ = now;
    }
    bool   validateSnapshotState(const uint8_t* data, std::size_t len) const override;

    /// The machine's stock clock (NTSC 1.0227 / PAL 1.0156 MHz): the speed
    /// multiplier (set speed / stock, under 1.0 for the rows below stock)
    /// and the millisecond delays are derived from it.
    void   setStockClockHz(double hz) { if (hz > 0) stockHz_ = hz; }
    void   setBootFast(bool on) { bootFast_ = on; }
    /// The //c Plus's soldered CGGA rather than a socket Zip: it always
    /// boots fast, so a blob whose boot-fast byte is 0 came from the user's
    /// //e Zip (a //c Plus snapshot saved before 2026-10-21) and is not this
    /// chip's state — the restore takes the reset state the ROM leaves.
    void   setSoldered(bool on) { soldered_ = on; }
    bool   bootFast() const { return bootFast_; }

    /// The cache speed a $C05D byte selects, in Hz (§ Speed register).
    static double speedHzFor(uint8_t c05d);

    // Diagnostics / tests.
    bool    unlocked() const { return unlocked_; }
    bool    fast() const { return fast_; }
    uint8_t speedRegister() const { return speed_; }
    double  setSpeedHz() const { return speedHzFor(speed_); }
    uint8_t slotSpeakerMask() const { return slotSpk_; }
    bool    delayActive(uint64_t now) const { return now < slowUntil_; }

private:
    void tempDelay(int ms, bool condition, uint64_t now);

    double   stockHz_   = static_cast<double>(POM2_CPU_CLOCK_HZ);
    bool     bootFast_  = true;
    bool     soldered_  = false;
    bool     unlocked_  = false;
    int      stage_     = 0;       // MAME m_accel_stage: $5A writes seen
    bool     fast_      = true;
    bool     disableDelay_ = false;
    uint8_t  speed_     = kResetSpeed;   // the last $C05D written unlocked
    uint8_t  slotSpk_   = kResetSlotSpk;
    uint8_t  gameIo_    = kResetGameIo;
    std::array<uint16_t, 32> cachedPc_{};   // staysInChip, by PC mod 32; 0 = none
    uint64_t slowUntil_ = 0;       // MAME m_acceltimer, as an emuCycles deadline
};

} // namespace pom2

#endif // POM2_ZIP_CHIP_H
