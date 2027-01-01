# Upstream citations — what the re-pin of 2026-12-20 found wrong

A pass under `BRIEF-parite-amont.md`, made during the bug hunt of 2026-12-20.
Every MAME `file:line` citation that carried no revision (741 of them, in 91
files) was re-located at `mame0289` — or at the commit its code really came
from — and re-numbered. Most of the old numbers matched no tag from mame0255
to mame0289: they had been read off `master` at unrecorded dates.

This file keeps what a renumbering cannot fix: the citations whose CLAIM does
not match the cited code. Each is a comment or a doc sentence to correct, or
a place where POM2 diverges from MAME without saying so. Re-checked against the
tree on 2027-01-01: the corrected ones are named in one line per section, the **open** ones
keep their evidence. POM2 line numbers are those of 2026-12-20; search the
quoted words.

## apple2e / apple2 / apple2video (Memory, display, //c glue, Zip)

Corrected: Shift on PB2 (`PaddleInputs.h`: the X6 mod, default Off; MAME's
header, `apple2e.cpp:38-44 @ mame0289`, has it standard only on the Platinum), the
`CLRIOUDIS` and `window_size` pins, the `$C040` strobe, the `CNXX_UNCLAIMED`
pointer, the `$C060-$C06F` mirror.

Open (wording only):

1. **src/Memory.cpp:1160** — "`apple2e.cpp:2057-2065` `lower_irq` is `m_isiic || m_isace500`": `lower_irq` itself has no machine test (`:1335-1343`); the //c gate is at its CALL SITES: `:1811` (`(m_isiic || m_isace500) && !m_ioudis` → DisVBL `lower_irq(IRQ_VBL)` at 1824) and `:2014-2017` (`$C070-$C07F`: `if (m_isiic || m_isace500) lower_irq(IRQ_VBL);`). Wording only.

Checked and TRUE at mame0289 (no change beyond the renumbering): //c INTCXROM forced on at machine_reset and reset_w (1275-1283, 1423-1431); reset_w never touches the aux slot (1404-1476, only `auxbank_update()` + `m_a2bus->reset_bus()`); LC reset state (1237-1242, 1448-1453); `m_ioudis = true` in machine_reset only (1234); $C011-$C01F `| m_transchar` (2068-2111); VBLBAR polarity (2092-2093); RDVBLMSK / RDIOUDIS / RDDHIRES //c-only with floating bits (2262-2263, 2286-2292); $C02x romswitch flip + //c+-only MIG reset (1884-1911); update_slotrom_banks ORs m_isiic (1614, 1630); MIG `$CC40` IWM reset (666-669); sel35_w empty (739-741); 32 KB //c-class → A2BUS_IWM at sl6, ROM 255 → DISKIING (5294, 5333-5357, COMP 6396-6410); apple2cp add_35 ×2 (5327-5328); flash 555 `(machine().time() * 4).seconds() & 1` (1175); bit7_mask (827); lores Double word builder (719-720); artifact LUT (433-473).

## z80scc (Scc8530Device)

Corrected: the Ext/Status `else` branch (`819-826 @ b84b1638`; absent at
mame0289 and at 588eeb33), the "reset IP" pointer (`806-811 @ mame0289`), the
15 "master" rows (false at mame0289, now pinned `@ b84b1638`, two excepted below), the WR14 reset
(MAME agrees since `45b68642`). `9238ecee` and `75b70f71` are in the pin table
of docs/dev/chip-scc8530.md § Zilog Z8530 SCC (`Scc8530Device`).

The `else` branch first appears at `7e6ea4a5` (813-820). What mame0289 does
instead, for the "master" rows (`z80scc.cpp @ mame0289`):

- a channel A reset clears both channels' interrupts (1163-1167, 666-677);
- `trigger_interrupt` returns without setting IP when MIE is clear (743-748);
- `z80daisy_irq_state` has no MIE test (560-586), nor has the acknowledge (600-601);
- WR1 has no `reset_ip` (1866-1903); WR9 ends without `check_interrupts()` (2056);
- the Special Condition interrupt is unconditional (2393), and so is the BRG
  Zero Count one, WR1 D0 not tested (1173-1177);
- the receive FIFO has 3 slots, 8 on an ESCC (1049).

Open (the `.cpp` header is corrected):

1. **Stale pin headers.** `Scc8530Device.h:17-25` still says the port is "pinned to … 588eeb33" plus the 09-29 master fixes. docs/dev/chip-scc8530.md § Zilog Z8530 SCC (`Scc8530Device`)'s pin table says the code follows 588eeb33 → 19d729b6 in full, plus 2071f9aa, 17842be9 (in part), c80d0854 and ee22203c. Even the `.cpp`'s own citations use six different pins. The `.h` sentence "Line numbers cited as 'master' refer to that newer file" no longer names a revision: master was `75b70f71` on 2026-12-20, and the numbers are `b84b1638`'s.
2. **Two "MAME master" without a revision** in `Scc8530Device.cpp`: "MAME master's INT_PRIORITY is this order" (`kSccPriority`) and "MAME master's 3 + 1" (`kSnapVersion`). The 3 + 1 ring is `z80scc.cpp:1060-1062 @ b84b1638`; mame0289 has 3 slots (`:1049`).

## IWM and floppy (IWMDevice, Sony35Drive, DiskImage)

All corrected. The trap to remember: POM2's IWM write path is a hybrid. The
`writeStart()` call and the write-destination latch come from `c690a9ed43`
(iwm.cpp) and `7870bf4b4a` (floppy.cpp), neither in mame0289, while
`flushWrite` and `writeClockStop` (`fluxWriteStart_ = 0`, iwm.cpp:384, a line
`c690a9ed43` no longer has) are mame0289's. At mame0289 `write_flux` writes to
the head's CURRENT track (`floppy.cpp:1232`). `cache_weakness_setup`'s
"one entry or less is weak" test is `7870bf4b4a`'s too, reverted by
`0e882c0f2b`; at mame0289 (`floppy.cpp:1158-1165`) a blank track is weak
because its entry is MG_N.

## Serial, network, clock (SSC, CS8900A, W5100, ThunderClock)

Corrected: the immediate interrupt when a command write arms the transmitter
is stated as POM2's own (MAME raises it at the next STATE_START, up to one
character time later; whether the silicon raises it at once, as a level-driven
TDRE IRQ, still needs a grade-B source or an F), and the
DTR-drop comment in `applyCommandReg` says that MAME keeps TDR where POM2 drops
it. Open:

1. **`src/SuperSerialCard.cpp`, a TDR write with DTR de-asserted** ("drop the
   byte on the floor rather than queue it for a future re-assert"), under a
   MAME citation (`mos6551.cpp:384-388`). MAME *does* keep it for the
   re-assert: `write_tdr` (310-314) keeps the byte with SR_TDRE clear, and when
   DTR returns the restart gate (715-719 @ mame0289) enters STATE_START, which
   sends `m_tdr` (737-746). Only the shift register's character is lost there
   (output forced to MARK). POM2's drop is a deliberate divergence ("Leaving
   the CTS-held byte would let a later cable change transmit stale data") and
   should be worded as one.

2. **"Dropped every byte" — `DEV.md:15496` and `src/SuperSerialCard.cpp:1786-1788`**
   (`mos6551.cpp:317-321` → `384-388, 701`). This is a nuance, not a reversal. With DTR
   de-asserted, MAME's transmitter does not run (`if (!m_tx_clock && !m_dtr)`, l. 701). Each
   TDR write overwrites the last one (310-314), and the last byte waits in TDR with TDRE = 0
   until DTR is asserted. So every byte but the last is lost, and the last is held, not
   dropped. "Dropped every byte" is right as long as DTR is never asserted.

3. **`src/SuperSerialCard.h:784-785`** (`mos6551.cpp:234` → 278). POM2 says the error flags are
   sticky, "cleared only by read of RDR". MAME's programmed reset also clears OVERRUN:
   ```
   mos6551.cpp:316-318 @ mame0289
   void mos6551_device::write_reset(uint8_t data)
   {
    m_status &= ~SR_OVERRUN;
   ```
   `device_reset` (141) also rebuilds `m_status`. POM2's own `applyProgrammedReset` already
   clears OVERRUN (SuperSerialCard.cpp ~l. 933), so only the comment is wrong. The same
   sentence is at `SuperSerialCard.cpp:1945-1946` ("only a read of RDR clears these").

No other claims were found false. These were checked and hold at mame0289:
- the DCD/DSR IRQ gated on `!m_dtr` alone (534-555);
- the RDR overrun (651-652);
- echo through the DTR gate (701 + 703-713);
- the CTS mask on TDRE (286-289);
- the programmed reset keeping parity bits 5-7 (322);
- the RX IRQ per assembled byte (668-674);
- the CTS hold of TDR (715-746);
- `read_rdr` not touching the IRQ (275-280).

For the ThunderClock:
- C=7 → MODE_TEST on the parallel field (198-205, `is_serial_mode` 63-67);
- CLK shifting only in MODE_SHIFT (393);
- 32 Hz TP in testmode for SHIFT/TIME_READ (240-242, 307-309);
- MODE_TEST leaving `m_timer_tp` alone (344-358);
- the binary month (124, 263);
- the DATA_OUT rates: HOLD 1 Hz, TIME_READ 0.5 Hz / 512 Hz in test (222-311).

For the CS8900A:
- the RXEVENT L,L,L re-read pops a new frame (952-972);
- RXCTL decode (802-814);
- the queue evicting the oldest (1506-1509);
- the MAC surviving reset (334-337).

## Sound, 6522, CPU, RAM cards

Corrected: the Echo+ ranges, "replaces bit 7" for T1's PB7 output, and the
wrong pointers in `AyPsgSynth.h`, `Via6522.h` and `docs/test_corpus.md`.
Open:

1. **DEV.md:4849-4850.** POM2 says: "Chip 0 → left, chip 1 → right, `/3` per side
   (`a2mockingboard.cpp:161-165`)". The `/3` is not MAME's.
   - `a2mockingboard.cpp:162 @ mame0289` reads
     `m_ay1->add_route(ALL_OUTPUTS, "speaker", 0.5, 0);`.
   - An AY8913 keeps three streams. `ay8910.cpp:1286-1290 @ mame0289` sets `m_streams = 1;`
     only with `AY8910_SINGLE_OUTPUT`, and `m_flags(AY8910_LEGACY_OUTPUT)` is at :1580.
   - So MAME sums the three channel streams at gain 0.5 per side. The `/3` is POM2's own
     normalisation and should be stated as such. The left/right part is correct.
2. **src/Via6522.h:737** calls the function `ca1_w`. At mame0289 it is `write_ca1`
   (`6522via.cpp:1097`). `ca1_w` is only the name in its header comment (1094).
3. **DEV.md:4852, src/Mockingboard.cpp:264 and :737**: "MAME centres the card's speech chip
   (`:186-189`)" is true. But that chip is `VOTRAX_SC01A(config, m_sc01, 1022727);` with
   routes `…, 1.0, 0` / `…, 1.0, 1`, not an SSI263. The Sound II rule borrows MAME's
   centring by analogy; the text should not suggest that MAME models an SSI263 there.
   `a2mockingboard.cpp:347-349` says "When the SSI-263 is emulated…": MAME does not emulate it.

## 6845, Videoterm, printer cards, mouse

Corrected or settled: the HD6845S interlace pointer (`1275-1277 @ dc524e15`);
the floating status bits of the Apple Parallel `n4` and of the Grappler (1981),
now [B] from the schematics, where MAME @ mame0289 returns constants
(`a2pic.cpp:220-221`: bits 1-6 = 0, bit 0 = /ACK XOR the SW1:5 polarity switch;
`grappler.cpp:293-298`: `0xf0`, and `0xff` at 302, each with a
"TODO: actually open bus")
([printer detection](../printer-detection.md)).

Pin hazard, correct as pinned:

1. **Videoterm "open bus" is false at mame0289** — DEV.md:2268-2269 ("`$CE00-$CFFF` open bus"), `src/VidexVideotermCard.h:34`
   ("`$CE00-$CFFF    open bus`"), `src/VidexVideotermCard.cpp:99` (`return openBus();` for offsets ≠ 1) and `:131`
   (`return openBus();` for offset ≥ 0x600), all citing a2videoterm.cpp. At mame0289:
   - a2videoterm.cpp:386-391 @ mame0289: `if (offset == 1) { return m_crtc->register_r(); } return 0xff;`
   - a2videoterm.cpp:448-456 @ mame0289: `if (offset < 0x400) { return m_rom[offset]; } else { return m_ram[(offset & 0x1ff) + m_rambank]; }` — `$CE00-$CFFF` mirrors the VRAM window.
   At dc524e15 (a2videoterm.cpp:391, 453-458) these are `return get_open_bus();` / `else if (offset < 0x600) ... else return get_open_bus();`
   — POM2 is right against dc524e15. Not a code bug; a pin hazard: hence `@ dc524e15` for the whole family.

Open (wording only, not observable on the Mouse MCU):

2. **Minor — `src/M68705P3.cpp:387-393`** says MAME's `update` makes "the external-pin-only TIMER source … stop the counter dead".
   m68705.cpp:1019-1023 @ mame0289: `if (m_source == DISABLED || (m_source == CLOCK_TIMER && !m_timer)) return;` then
   `prescale = (m_prescale & ((1 << m_divisor) - 1)) + ((m_source == TIMER) ? m_timer_edges : count);` — TIMER is NOT an early return:
   with no edges TDR does not move (same effect), but `m_prescale = prescale & 0x7f` (1030) still clears the prescaler bits above
   the divisor each update, which POM2's early return skips. CLOCK_TIMER gates on the pin, which starts high
   (m68705.h:53 `, m_timer(true)`), so POM2's unconditional count matches MAME while the pin is unwired. Not observable on the
   Mouse MCU (MOR selects CLOCK); wording only.
