# Upstream citations — what the re-pin of 2026-12-20 found wrong

A pass under `BRIEF-parite-amont.md`, made during the bug hunt of 2026-12-20.
Every MAME `file:line` citation that carried no revision (741 of them, in 91
files) was re-located at `mame0289` — or at the commit its code really came
from — and re-numbered. Most of the old numbers matched no tag from mame0255
to mame0289: they had been read off `master` at unrecorded dates.

This file keeps what a renumbering cannot fix: the citations whose CLAIM does
not match the cited code. Each is a comment or a doc sentence to correct, or
a place where POM2 diverges from MAME without saying so. Applied on the day:
the Shift-key and `$C040` sentences in `Memory.*`, the two Super Serial Card
sentences, the IWM `data_w` sentence, the 6522 PB7 wording and the
Mockingboard mixing sentence. The rest is open.

## apple2e / apple2 / apple2video (Memory, display, //c glue, Zip)


1. **src/Memory.h:1138-1141** — "Shift (with the SHK jumper set, which is the factory default on enhanced //e) to PB2 ($C063). MAME `apple2e.cpp:1908-1913` honours this." At mame0289 MAME reads Shift on PB2 only when its "Shift key = SW2" configuration is ON, and that defaults OFF:
   `apple2e.cpp:4104-4107 @ mame0289`: `PORT_START("kbd_shift_mod")` / `PORT_CONFNAME(1, 0, "Shift key = SW2")` / `PORT_CONFSETTING(0, DEF_STR(Off))` / `PORT_CONFSETTING(1, DEF_STR(On))`;
   `:2158-2160`: `case 0x63:  // button 2 (or SHIFT key, on IIe Platinum)` … `return ((m_kbd_shift_mod.read_safe(0) ? (m_kbspecial->read() & 0x06) == 0 : m_gameio->sw2_r()) ? 0x80 : 0) | uFloatingBus7;`
   and MAME's header says the mod is standard only on the Platinum: `:38-44`: "IIe Platinum: … SHIFT key on button 2 …" / "NOTE: On IIe Platinum h/w (or IIe and IIe enhanced, if pad X6 on the motherboard is soldered to enable the SHIFT key mod) …". POM2's own CLAUDE.md (§ Keyboard wiring) already says `keyboard_shift_key_mod` defaults OFF "as MAME's kbd_shift_mod". The comment is stale twice over ("factory default on enhanced //e" is grade E at best and contradicts MAME's reading). Fix: replace with "[D] MAME apple2e.cpp:2158-2160, 4104-4107 @ mame0289: Shift on PB2 only with the X6 mod (config default Off; standard on the Platinum, :38-44)".
2. **src/Memory.h:1839** — `:2569-2587` sits under the `@ mame0289` of line 1838 but is mame0288 numbering (the `CLRIOUDIS does not exist on IIe` gate is at 2567 in mame0288, 2621 in mame0289; at mame0289 2569-2587 is the Zip `$C05C/$C05E` code). A wrong pin is worse than none; replacement `:2621-2639 @ mame0289` (in the TSV).
3. **DEV.md:10771** — same defect: `iwm.cpp:335-347 half_window_size (@ mame0289) / :302-313 window_size` — window_size is at 349-361 at mame0289 (302-313 is unrelated). In the TSV.
4. **src/Memory.cpp:1248-1249** — "$C040 utility strobe — MAME pulses the game I/O connector's STRB pin … on every access." At mame0289 it is gated off on the //c: `apple2e.cpp:1916-1921`: `case 0x40:  // utility strobe (not available on IIc)` / `if (!m_isiic) { m_gameio->strobe_w(0); m_gameio->strobe_w(1); }`. POM2 wires no sink, so no behaviour changes, but "every access" should read "every access except on the //c" (docs/decisions/project-scope.md:189 already records the gate as a deliberate skip).
5. **src/Memory.cpp:1160** — "`apple2e.cpp:2057-2065` `lower_irq` is `m_isiic || m_isace500`": `lower_irq` itself has no machine test (`:1335-1343`); the //c gate is at its CALL SITES: `:1811` (`(m_isiic || m_isace500) && !m_ioudis` → DisVBL `lower_irq(IRQ_VBL)` at 1824) and `:2014-2017` (`$C070-$C07F`: `if (m_isiic || m_isace500) lower_irq(IRQ_VBL);`). Wording only.
6. **DEV.md:6787** — `apple2e.cpp:216` for "claims only while m_cnxx_slot == CNXX_UNCLAIMED": line 214 at mame0289 is only the constant (`static constexpr int CNXX_UNCLAIMED = -1;`); the test is in read_slot_rom `:2928` and write_slot_rom `:2967`. Pointer, not claim.
7. **src/Memory.cpp:1448** lists seven line numbers for the `$C060-$C06F` mirror; MAME has EIGHT mirrored case pairs (`:2131-2132` … `:2177-2178`). Pointer.

Checked and TRUE at mame0289 (no change beyond the renumbering): //c INTCXROM forced on at machine_reset and reset_w (1275-1283, 1423-1431); reset_w never touches the aux slot (1404-1476, only `auxbank_update()` + `m_a2bus->reset_bus()`); LC reset state (1237-1242, 1448-1453); `m_ioudis = true` in machine_reset only (1234); $C011-$C01F `| m_transchar` (2068-2111); VBLBAR polarity (2092-2093); RDVBLMSK / RDIOUDIS / RDDHIRES //c-only with floating bits (2262-2263, 2286-2292); $C02x romswitch flip + //c+-only MIG reset (1884-1911); update_slotrom_banks ORs m_isiic (1614, 1630); MIG `$CC40` IWM reset (666-669); sel35_w empty (739-741); 32 KB //c-class → A2BUS_IWM at sl6, ROM 255 → DISKIING (5294, 5333-5357, COMP 6396-6410); apple2cp add_35 ×2 (5327-5328); flash 555 `(machine().time() * 4).seconds() & 1` (1175); bit7_mask (827); lores Double word builder (719-720); artifact LUT (433-473).

## z80scc (Scc8530Device)


1. **DEV.md:13015-13017, Scc8530Device.cpp:455 (also CHANGELOG.md:20087, out of the scan scope).** The text says POM2 "keeps upstream's `else` branch (`z80scc.cpp:1189-1197`, *Update latched value to match current status*)". That branch is **absent** at mame0289 and at the file's own pin, 588eeb33. At mame0289 the else branch only logs:
   `z80scc.cpp:812-816 @ mame0289`:
   ```
    }
    else
    {
        LOGINT(" - More external/status interrupts to serve: %02x\n", ((lrr0 & wr15 & 0xf8) ^ (rr0 & wr15 & 0xf8)));
    }
   ```
   At every revision, lines 1189-1197 are in `tra_callback`. The branch first appears at `7e6ea4a5`, lines 813-820. At `b84b1638` it is lines 819-826, and at master `75b70f71` lines 820-827. Replacement: `819-826 @ b84b1638`. Also in DEV.md:13015, the POM2 self-citation `Scc8530Device.cpp:443-471` is off by 3: `updateExtInt` now spans 440-468.
2. **Scc8530Device.cpp:449.** `z80scc.cpp:1182-1187` is called the "reset IP for external interrupts" block, but those lines are `tra_callback` at 588eeb33. The block is at `806-811 @ mame0289` (and 588eeb33). The claim itself holds at mame0289.
3. **The 15 "master" rows are false at mame0289.** Each describes b84b1638 behaviour that mame0289 does not have. The code that contradicts them at mame0289:
   - `.cpp:272`, `.h:380`, `.cpp:364`: per-channel reset. 0289 has `z80scc.cpp:1163-1167 @ mame0289`: `// reset interrupts` / `if (m_index == z80scc_device::CHANNEL_A) { m_uart->reset_interrupts(); }`. Its `reset_interrupts()` at 666-677 zeroes all six `m_int_state`.
   - `.cpp:405/415`: IP set whatever MIE is. 0289 has `z80scc.cpp:743-748 @ mame0289`: `if (!(m_wr9 & WR9_BIT_MIE)) { LOGINT("Master Interrupt Enable is not set, blocking attempt to interrupt\n"); return; }`.
   - `.cpp:326/345`: MIE masks the request in `z80daisy_irq_state`. 0289's function (560-586) has no MIE test.
   - `.cpp:478`: no IUS without MIE. 0289 has `z80scc.cpp:600-601 @ mame0289`: `// find the first channel with an interrupt requested` / `if (elem & Z80_DAISY_INT)`.
   - `.cpp:831/855`: `reset_ip` in WR1. 0289's `do_sccreg_wr1` (1866-1903) ends with `m_uart->check_interrupts();` and has no `reset_ip`.
   - `.cpp:969`: WR9 rechecks /INT. 0289's `do_sccreg_wr9` ends at 2056 without `check_interrupts()`.
   - `.cpp:1054`: Special Condition gated by the WR1 mode. 0289 has `z80scc.cpp:2393 @ mame0289`: `m_uart->trigger_interrupt(m_index, INT_SPECIAL);`, unconditional.
   - `.cpp:1674`: BRG Zero Count gated by WR1 D0. 0289 has `z80scc.cpp:1173-1177 @ mame0289`: `TIMER_CALLBACK_MEMBER(z80scc_channel::brg_tick) { // wr15 & WR15_ZEROCOUNT is implied ... m_uart->trigger_interrupt(m_index, INT_EXTERNAL); }`.
   - `.cpp:1765`, `.h:304`: 3+1 ring. 0289 has `z80scc.cpp:1049 @ mame0289`: `m_rx_fifo_sz = (m_uart->m_variant & z80scc_device::SET_ESCC) ? 8 : 3;`.
4. **Stale pin headers.** `Scc8530Device.h:17-25` and `Scc8530Device.cpp:17-19` still say the port is "pinned to … 588eeb33" plus the 09-29 master fixes. DEV.md § Zilog Z8530 SCC's pin table says the code follows 588eeb33 → 19d729b6 in full, plus 2071f9aa, 17842be9 (in part), c80d0854 and ee22203c. Even the `.cpp`'s own citations use six different pins. The `.h` sentence "Line numbers cited as 'master' refer to that newer file" no longer names a revision: master is `75b70f71` today, and the numbers are `b84b1638`'s.
5. **DEV.md § Zilog Z8530 SCC, "Two deliberate divergences — WR14 reset"; Scc8530Device.cpp:298-309.** The text says "MAME does `m_wr14 &= 0xf0; m_wr14 |= 0x30` … AMONT FAUX … upstream contradicts itself". That is true at mame0289 (`z80scc.cpp:513-516 @ mame0289`) and at c80d0854, but **stale against MAME master**. Commit `45b68642` (2026-11-15, "machine/z80scc.cpp: Clear WR14 local loopback and auto echo on hardware reset") changed it to `m_chanA->m_wr14 &= 0xc0; m_chanA->m_wr14 |= 0x20;` (75b70f71:515-518). MAME now agrees with POM2 and the AMD manual. This is grade-D corroboration of POM2's [B] reading, and the comment should name its revision (`@ mame0289`). Separately, `9238ecee` ("Fix transmitter stalling after a baud rate generator change") and `75b70f71` (RTxC/TRxC inputs) are unexamined. 9238ecee touches the delayed-BRG path, which POM2 ports (`.cpp:1541`).

## IWM and floppy (IWMDevice, Sony35Drive, DiskImage)


1. **`src/IWMDevice.cpp:558-560` (dataW comment)** — "1. Always latch the data byte (visible via
   $C0nF read once the controller is back in MODE_IDLE)." False at mame0289 (and at 0287): in idle
   nothing returns `m_data`.
   `iwm.cpp:127-131 @ mame0289`:
   ```
   switch(m_control & 0xc0) {
   case 0x00: return m_active ? m_data : 0xff;
   case 0x40: return (m_status & 0x7f) | ((!m_floppy || m_floppy->wpt_r()) ? 0x80 : 0x00);
   case 0x80: return m_whd;
   case 0xc0: return 0xff;
   ```
   (The 2026-11-01 IWM audit flagged the same sentence; it is still there. POM2's read() follows
   MAME, only the comment is wrong.)

2. **The write_start family claims MAME behaviour that does not exist at mame0289** — true only on
   master after it (c690a9ed43, 2026-08-16):
   - `src/IWMDevice.cpp:651` "MAME `iwm.cpp:342`: `m_floppy->write_start(cycles_to_time(m_last_sync))`"
   - `src/IWMDevice.cpp:653`, `src/Sony35Drive.cpp:505-511`, `src/Sony35Drive.h:457-459, 510-512`:
     `floppy_image_device::write_start` latches `m_write_cyl/m_write_ss`, `write_do_flush` commits there.

   At mame0289 the IWM's `write_clock_start` makes no such call, `iwm.cpp:368-376 @ mame0289`:
   ```
   void iwm_device::write_clock_start()
   {
    if(is_sync() && m_q3_clock) {
        m_q3_clock_active = true;
        m_last_sync = machine().time().as_ticks(m_q3_clock);
    }
    m_flux_write_start = m_last_sync;
    m_flux_write_count = 0;
   }
   ```
   and floppy.cpp @ mame0289 has no `write_start`, `m_write_cyl`, `m_write_ss` or `write_do_flush`
   at all; `write_flux` (1209-) writes to the head's CURRENT track:
   `floppy.cpp:1232 @ mame0289`: `std::vector<uint32_t> &buf = m_image->get_buffer(m_cyl, m_ss, m_subcyl);`
   So POM2's IWM is a hybrid: `flushWrite` and `writeClockStop` (`fluxWriteStart_ = 0`,
   iwm.cpp:384 @ mame0289; c690a9ed43's write_clock_stop has no such line) are mame0289's, while the
   `writeStart()` call and the write-destination latch are c690a9ed43's. The TSV pins those lines to
   `c690a9ed43` (iwm.cpp) and `7870bf4b4a` (floppy.cpp, where the numbers are exact; 734fee1168, the
   newest floppy.cpp, has write_start at 1310-1329 and the latch at 1322-1323). Not a code defect —
   the later MAME behaviour is the better one — but DEV § IWM should say the write path is taken from
   c690a9ed43, not mame0289.

3. **`src/Sony35Drive.cpp:774`** — "MAME floppy.cpp:560 device reset: `m_dskchg = exists() ? 1 : 0`".
   The line is right but it is **device_start**, not device reset (`floppy.cpp:543-560 @ mame0289`,
   `void floppy_image_device::device_start()` … `m_dskchg = exists() ? 1 : 0;`).
   `floppy_image_device::device_reset` (`floppy.cpp:603-… @ mame0289`) touches neither `m_dskchg` nor
   `m_cyl`. POM2 puts the assignment in `Sony35Drive::reset()`, which every `hardReset()` reaches
   (`EmulationController_Reset.cpp:52` → `SmartPortHub::reset()` → each drive), and the same
   function also sets `track_ = 0`. See (4) for the consequence.

4. **`tests/diskii_lss_smoke_test.cpp:719`** — "MAME … `cache_weakness_setup` (floppy.cpp:1176) marks
   a cell buffer of one entry or less weak and serves noise." That describes `7870bf4b4a`
   (`if(buf.size() <= 1)`, floppy.cpp:1188 there), reverted by `0e882c0f2b`. At mame0289
   `floppy.cpp:1158-1165`:
   ```
   void floppy_image_device::cache_weakness_setup()
   {
    u32 type = m_cache_entry & floppy_image::MG_MASK;
    if(type == floppy_image::MG_N || type == floppy_image::MG_D) {
        m_cache_weak = true;
        m_cache_weak_start = m_cache_start_time;
        return;
   ```
   — no buffer-size test; a blank track is weak because its entry is MG_N. The test's conclusion
   (blank track → noise) still holds; the mechanism quoted is a reverted revision's.

5. **Citations that name the wrong FILE** (the claim itself is fine): `src/IWMDevice.h:271`
   (`iwm.cpp:31-35` → the MODE_ enum is `iwm.h:44-48`), `:279` (`iwm.cpp:38-46` → `iwm.h:51-59`),
   `:355` (`iwm.cpp:55-65` → registers declared `iwm.h:69-71`). At mame0289 iwm.cpp 31-57 is
   device_start's `save_item` list.

6. Minor nuance, not counted as wrong: `DEV.md:10748`, `Sony35Drive.cpp:800` say "load() sets
   m_dskchg = 1 (672-673)". It is `init_floppy_load`, and conditional:
   `floppy.cpp:672-673 @ mame0289` `if (m_dskchg_writable) m_dskchg = 1;` — true for every Sony
   because `mac_floppy_device`'s constructor sets `m_dskchg_writable = true` (floppy.cpp:3211).

## Serial, network, clock (SSC, CS8900A, W5100, ThunderClock)


1. **`src/SuperSerialCard.cpp:838-843`** (citation `mos6551.cpp:293-307` at l. 840). POM2 says
   that arming the transmit interrupt while the transmitter is empty "raises the interrupt
   immediately (MAME `mos6551.cpp:293-307`, `update_irq` re-evaluates on every command write)".
   MAME does not do this. `write_command` only ever **clears** IRQ_TDRE and calls `update_irq`
   only in the two clear branches:
   ```
   mos6551.cpp:363-370 @ mame0289
    m_tx_irq_enable = transmitter_controls[transmitter_control][0] && !m_dtr;
    ...
    if (!m_tx_irq_enable && (m_irq_state & IRQ_TDRE))
    {
        m_irq_state &= ~IRQ_TDRE;
        update_irq();
    }
   ```
   `update_irq` (229-239) only maps `m_irq_state` onto the line. IRQ_TDRE is set in one place
   only, `transmitter_clock`'s STATE_START:
   ```
   mos6551.cpp:758-762 @ mame0289
                if (m_tx_irq_enable && m_tx_output != OUTPUT_BREAK)
                {
                    m_irq_state |= IRQ_TDRE;
                    update_irq();
                }
   ```
   So in MAME the first TX interrupt comes at the next STATE_START, up to one character time
   later. It does not come at the command write. POM2's immediate interrupt may still be the
   silicon's behaviour (a level-driven TDRE IRQ, the [B] R6551/W65C51N data sheets). But it
   cannot cite MAME: it needs a grade-B source or an F. The same claim is repeated without a
   line number at `SuperSerialCard.h:733-735` ("the immediate one a command write that ARMS it
   produces").

2. **`src/SuperSerialCard.cpp:851-854`** (`mos6551.cpp:317-321` → 384-388). POM2 says that when
   DTR de-asserts, "the transmitter stops, and what it still held — the byte in TDR, the one in
   the shift register — never goes out". In MAME that is true for the shift register: the output
   is forced to MARK, so the rest of that character is lost. It is false for **TDR**. `write_tdr`
   (310-314) keeps the byte with SR_TDRE clear. When DTR is asserted again, the restart gate
   sends it:
   ```
   mos6551.cpp:715-719 @ mame0289
            if (!m_cts && m_tx_output == OUTPUT_MARK && !(m_status & SR_TDRE))
            {
                m_tx_state = STATE_START;
                m_tx_counter = 0;
            }
   ```
   Then STATE_START sends `m_tdr` (737-746). POM2 drops it on purpose (l. 864-870, "Leaving the
   CTS-held byte would let a later cable change transmit stale data"). That is a deliberate
   divergence and should be worded as one, not credited to MAME. The same point applies to
   l. 1476-1478 ("drop the byte on the floor rather than queue it for a future re-assert"):
   MAME *does* keep it for the re-assert.

3. **"Dropped every byte" — `DEV.md:15496` and `src/SuperSerialCard.cpp:1786-1788`**
   (`mos6551.cpp:317-321` → `384-388, 701`). This is a nuance, not a reversal. With DTR
   de-asserted, MAME's transmitter does not run (`if (!m_tx_clock && !m_dtr)`, l. 701). Each
   TDR write overwrites the last one (310-314), and the last byte waits in TDR with TDRE = 0
   until DTR is asserted. So every byte but the last is lost, and the last is held, not
   dropped. "Dropped every byte" is right as long as DTR is never asserted.

4. **`src/SuperSerialCard.h:784-785`** (`mos6551.cpp:234` → 278). POM2 says the error flags are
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


### 1a. False statements about MAME

1. **src/EchoPlusTMS5220Card.h:2-4.** POM2 says: "a2mockingboard.cpp:210-219,307-310,
   360-363,453-474,585-607 @ a2b6ba2d (the last two ranges are :582-604 @ mame0289)".
   The parenthesis is false:
   - Only the LAST range moved. At a2b6ba2d, `a2bus_echoplus_device::read_c0nx` is
     585-594 and `write_c0nx` 596-604. At mame0289 they are 582-591 and 593-601, so
     the range is 582-601 and not 582-604.
   - The `via1_out_b` range does not move: it is 453-472 at both revisions
     (`void a2bus_echoplus_device::via1_out_b(u8 data)` at 453, closing `}` at 472).
   - 453-474 and 585-607 also overshoot at a2b6ba2d itself. Lines 473-474 are a blank line
     and `void a2bus_phasor_device::via1_out_b`. Lines 605-607 run into
     `a2bus_mockingboard_device::device_reset`.

   Suggested text: `a2mockingboard.cpp:210-220,307-310,360-363,453-472,585-604 @ a2b6ba2d
   (the last range is :582-601 @ mame0289)`. The same overshoot is in
   **src/EchoPlusTMS5220Card.cpp:1** (`a2mockingboard.cpp:453-474,585-607 @ a2b6ba2d`, pinned
   on its line, so it is not in the TSV). Suggested: `453-472,585-604 @ a2b6ba2d`.

2. **DEV.md:4849-4850.** POM2 says: "Chip 0 → left, chip 1 → right, `/3` per side
   (`a2mockingboard.cpp:161-165`)". The `/3` is not MAME's.
   - `a2mockingboard.cpp:162 @ mame0289` reads
     `m_ay1->add_route(ALL_OUTPUTS, "speaker", 0.5, 0);`.
   - An AY8913 keeps three streams. `ay8910.cpp:1286-1290 @ mame0289` sets `m_streams = 1;`
     only with `AY8910_SINGLE_OUTPUT`, and `m_flags(AY8910_LEGACY_OUTPUT)` is at :1580.
   - So MAME sums the three channel streams at gain 0.5 per side. The `/3` is POM2's own
     normalisation and should be stated as such. The left/right part is correct.

3. **DEV.md:4751-4752** ("`t1Pb7` … is OR'd into `readPortB()` *ignoring DDRB*") and
   **src/Via6522.h:131** ("OR'd into every port-B read"). Neither MAME nor POM2 ORs:
   - MAME replaces bit 7: `input_pb`/`output_pb`/`read_pb` all do
     `pb = (pb & 0x7f) | (m_t1_pb7 << 7);` (`6522via.cpp:608, 618, 628 @ mame0289`).
   - POM2's own code replaces it too: `Via6522.h:342`,
     `pb = (pb & 0x7F) | (t1Pb7 ? 0x80 : 0x00)`.
   - An OR would leave bit 7 high when ORB.7 = 1 and the T1 output is low.

   The docs should say "replaces bit 7" or "overrides PB7".

### 1b. Wrong pointers (the claim is true, the lines show something else, at mame0287 AND mame0289)

| POM2 | Cited | What those lines are | Right lines @ mame0289 |
|---|---|---|---|
| src/AyPsgSynth.h:150 | `ay8910.cpp:998-1015` ("Counters are INTEGERS") | `ay8910_write_reg`'s `AY_PORTA`/`AY_PORTB` callbacks (`m_port_a_write_cb(m_regs[AY_PORTA]);`) | 1071-1105 (tone `tone->count += …; while (tone->count >= period)`, noise `++m_count_noise`) |
| src/AyPsgSynth.h:450 | `ay8910.cpp:1020` (`volume = step ^ attack`) | `break;` | 1148 `envelope->volume = (envelope->step ^ envelope->attack);` (and ay8910.h:259) |
| src/Via6522.h:225 | `6522via.cpp:415-449` (device_reset) | `clear_int` + `shift_out` | 329-362 `device_reset`. It does not touch `m_t1l*`/`m_t2l*`/`m_sr`, so the claim holds |
| src/Via6522.h:438 | `6522via.cpp:590-594` (T2CL read clears IFR.T2) | `read_pa() const` (mame0289); `input_pb` (mame0287) | 731-736, `case VIA_T2CL:` … `clear_int(INT_T2);` at 735 |
| src/Via6522.h:647 | `6522via.cpp:764-766` (T2CL write) | inside `read()`'s `VIA_T2CH` case | 945-947, `m_t2ll = data; break;` |
| src/AyPsgSynth.h:337 | `:1077` (`std::max<int>(1, tone->period)`) | `tone->count += is_expanded_mode() ? 16 : 1;` | 1076 |
| src/Via6522.h:656 and docs/test_corpus.md:128 | `:959` / `6522via.cpp:959` (`TIMER2_VALUE + IFR_DELAY`) | `m_t2_active = 1;` | 958 |
| DEV.md:5865 | `453-474,585-607` (Echo+) | see 1a.1 | 453-472, 582-601 |

### 1c. Minor
- **src/Via6522.h:737** calls the function `ca1_w`. At mame0289 it is `write_ca1`
  (`6522via.cpp:1097`). `ca1_w` is only the name in its header comment (1094).
- **DEV.md:4852, src/Mockingboard.cpp:264 and :737**: "MAME centres the card's speech chip
  (`:186-189`)" is true. But that chip is `VOTRAX_SC01A(config, m_sc01, 1022727);` with
  routes `…, 1.0, 0` / `…, 1.0, 1`, not an SSI263. The Sound II rule borrows MAME's
  centring by analogy; the text should not suggest that MAME models an SSI263 there.
  `a2mockingboard.cpp:347-349` says "When the SSI-263 is emulated…": MAME does not emulate it.

## 6845, Videoterm, printer cards, mouse


1. **Videoterm "open bus" is false at mame0289** — DEV.md:2268-2269 ("`$CE00-$CFFF` open bus"), `src/VidexVideotermCard.h:34`
   ("`$CE00-$CFFF    open bus`"), `src/VidexVideotermCard.cpp:99` (`return openBus();` for offsets ≠ 1) and `:131`
   (`return openBus();` for offset ≥ 0x600), all citing a2videoterm.cpp. At mame0289:
   - a2videoterm.cpp:386-391 @ mame0289: `if (offset == 1) { return m_crtc->register_r(); } return 0xff;`
   - a2videoterm.cpp:448-456 @ mame0289: `if (offset < 0x400) { return m_rom[offset]; } else { return m_ram[(offset & 0x1ff) + m_rambank]; }` — `$CE00-$CFFF` mirrors the VRAM window.
   At dc524e15 (a2videoterm.cpp:391, 453-458) these are `return get_open_bus();` / `else if (offset < 0x600) ... else return get_open_bus();`
   — POM2 is right against dc524e15. Not a code bug; a pin hazard: hence `@ dc524e15` for the whole family.
2. **`src/Hd6845Crtc.h:91` `mc6845.cpp:1278-1280`** is under the file header's `@ dc524e15` pin but wrong there:
   dc524e15:1278-1280 is `}` / blank / `/*` after the HD6845S ctor; the quoted "RN-2 shall be programmed …
   `m_interlace_adjust = 2`" is mc6845.cpp:1276-1277 @ dc524e15 (1274-1277 with the RN-1 pair), 1214-1215 @ mame0289.
   Row in the TSV (→ `1275-1277 @ dc524e15`). The claim itself is true.
3. **Apple Parallel `n4` / other reads** — `docs/printer-detection.md:340` ("read `n4` = ACK latch<<7 | open bus `& $7E` | /ACK")
   and `src/AppleParallelCard.h:30` attribute this to `a2pic.cpp:210-283`. MAME:
   a2pic.cpp:220-221 @ mame0289 `case 4U: return (m_ack_latch << 7) | (m_ack_in ^ BIT(m_input_sw1->read(), 4));`
   and :238 `return 0x00U;` for every other offset — bits 1-6 read 0, not open bus, and bit 0 is /ACK XOR the SW1:5 polarity switch.
   POM2's code (`AppleParallelCard.cpp:52-53, 64`) returns open bus. Either a deliberate deviation that needs its own grade and
   source (none is given), or a defect; the doc should not present it as MAME's.
4. **Grappler (1981) status "open bus & $F0"** (`docs/printer-detection.md:319`, `GrapplerClassicCard.h:28`, code `GrapplerClassicCard.cpp:43`) —
   grappler.cpp:293-298 @ mame0289 returns the constant `0xf0U | ...` with `// TODO: actually open bus`, and 302 `return 0xffU; // TODO: actually open bus`.
   POM2 implements MAME's TODO, not MAME; harmless, but the text under "MAME `a2bus_grappler_device`" should say so (grade it — no source for open bus is cited).
5. **Minor — `src/M68705P3.cpp:387-393`** says MAME's `update` makes "the external-pin-only TIMER source … stop the counter dead".
   m68705.cpp:1019-1023 @ mame0289: `if (m_source == DISABLED || (m_source == CLOCK_TIMER && !m_timer)) return;` then
   `prescale = (m_prescale & ((1 << m_divisor) - 1)) + ((m_source == TIMER) ? m_timer_edges : count);` — TIMER is NOT an early return:
   with no edges TDR does not move (same effect), but `m_prescale = prescale & 0x7f` (1030) still clears the prescaler bits above
   the divisor each update, which POM2's early return skips. CLOCK_TIMER gates on the pin, which starts high
   (m68705.h:53 `, m_timer(true)`), so POM2's unconditional count matches MAME while the pin is unwired. Not observable on the
   Mouse MCU (MOR selects CLOCK); wording only.
