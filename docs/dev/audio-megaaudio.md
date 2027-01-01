# MEGA Audio (a2heaven) and the card French Touch timed on

How the FPGA card's 6522 differs from a real one, what POM2 models of it, and why it is not the timing reference.

Files: `src/Mockingboard.{h,cpp}` (`Variant::MegaAudio`), `src/Via6522.h` (`Quirks`, `setMegaAudio`), `src/MegaAudioSlot.h`, `src/cardshortcuts/MegaAudioPlan.h`

## The timing reference is the real Mockingboard

French Touch's code (the DIX anthology and the current build of every title) is timed on a **real Mockingboard**, AY-3-8910 or 8913: the author's statement (Grouik, e-mail of 2026-11-29), and POM2 takes it as it stands. He started on a MEGA Audio, whose 6522 is **one cycle off**. Tom Charlesworth found it when a demo was shifted horizontally on his real Mockingboard: AppleWin #796 (2020-06-06 → 2020-07-04: MAD2 crashing on tomcw's //e, Mad Effect's GR/HGR edge, then the `TestMegaAudio` disk: T1 one-shot at 1, `CLI`, `LDA #1`, `LDA #2`: a real 6522 interrupts with A = 1, the MEGA Audio with A = 2). Fixed in June 2020 (`MAD2.DSK` of 10/2019 went from `SUB #26` to `SUB #25`).

**Calibrate on the current published build of a title, not on a disk image dated before that fix.**

POM2's 6522 calibration rests on [B] WDC § 2.6, [A] mb-audit on real WDC/Rockwell 6522s, and [A] French Touch's code on real Mockingboards: read-back bias (−1), IFR edge (N+2), free-running period (latch+2), reload after a one-shot. Table: [audio-mockingboard.md](audio-mockingboard.md#the-6522-pom2-against-its-sources). Two notes on citations:

- **TRIBU.** The chain `via_t1_rearm_chain` transcribes re-arms a continuous T1 from the counter read in the handler; it comes from the standalone 2020 disk. The source in the DIX repository (`TRIBU/Sources/main.a` @ b7a6f233) no longer reads the counter: the `ADC` lines are commented out and the links re-arm T2 with constants under the DIX loader. Cite the build.
- **The DIX loader's "IRL" T1CL/T2CL ranges** were read on a 6522 that reads T2, a real card: a MEGA Audio's T2 always reads `$00FF`.

## The card, and POM2's keys

[B] *MEGA Audio User's Guide* v0.01 (a2heaven, 2017-11-26) pp. 4-5, 13: the card sits in any slot and its control panel (`$CFFF`, `$Cn00`, `$C800G`) places "Mockingboard 1" and "Mockingboard 2" (no SSI263) in slots of their own, plus an A.L.F. and four S.A.M. DACs. POM2 models each personality as one card in the slot the panel gave it; assign the logical slots in Slot Config.

| MEGA Audio control panel | POM2 catalog key | Model |
|---|---|---|
| Mockingboard 1 (M), Mockingboard 2 (m) | `megaaudio` (`--slot N=megaaudio`) in each slot (`isMultiInstance`) | this page |
| A.L.F. (A) | `alf` | docs/dev/card-alf-music.md § A.L.F. Apple Music II: the original card's model; the guide names "3x SN76489N", "C2", six octaves, which the original matches |
| S.A.M. (S) | `megaaudio_sam` | docs/dev/card-sam.md § The MEGA Audio's four DACs (`megaaudio_sam`, `SamCard::Variant::MegaAudio`) |

The guide's example (slots 1 S.A.M., 2 A.L.F., 4 and 5 Mockingboards) is `--slot 1=megaaudio_sam --slot 2=alf --slot 4=megaaudio --slot 5=megaaudio`. The key is also `MockingboardModel::MegaAudio` in the SDK, `megaaudio` in a corpus manifest and in the libretro sound-card option.

**Control-panel ROM.** [B] The [manufacturer's guide](https://www.a2heaven.com/webshop/resources/pdf_document/18/86/3.pdf#page=12) distinguishes the physical slot selected by `$CFFF`, `$Cn00`, `$C800G` from the logical device assignments on p. 13. Page 20 offers programming details by request. POM2 can attach an optional local dump to a MEGA Audio Mockingboard, S.A.M. or explicitly designated A.L.F. in that physical slot ([user guide](../USER-GUIDE.md)). [F] The flat 2 KiB ROM model has been tested with synthetic bytes.

**Outside the model**: a separate physical slot with no logical function, private commands, non-volatile settings, the speaker level, board-specific mono mixing, LEDs. [F] Whether the MEGA Audio's A.L.F. reproduces the original's READY window and port order exactly is unmeasured (it is an FPGA); POM2 gives it the original's.

**Why a catalog key and not a setting**: it changes what the guest reads and when its interrupts land, and must come back from a session as itself, like the Sound II (`mockingboard_c`). The AY-3-8913 voicing is a setting because it is a listening choice that leaves the bus alone.

## What the 6522 does differently

**The modelled firmware** is the one on Andrew Roughan's card, measured with mb-audit 1.4A-1.4D in April 2023 (tomcw/mb-audit #9). The issue records no revision number, and the card can only be re-flashed with a JTAG programmer (Plamen Vaysilov, a2heaven, in AppleWin #796). The same card's 2021-09-05 observations agree wherever they overlap; no other revision has been measured.

| Grade | Source | Modelled |
|---|---|---|
| A | AppleWin #796, `TestMegaAudio` (2020-07-04, Archange427's card); mb-audit `DetectMegaAudioCard` @ 3b6eb43f | T1 interrupt one cycle late |
| A | mb-audit #9, `T6522_A_MA` (2023-04-09) | T1 counts `$FFFE` before reloading: T1 = 4 read 7 cycles after the arm gives `$FE` (a 6522: `$04`); the reads before the underflow are a 6522's |
| D | AppleWin @ d3c98bae `6522.cpp`, `kExtraMegaAudioTimerCycles = kExtraTimerCycles + 1` | the period is latch + 3, one-shot and continuous |
| A + D | mb-audit #9, `T6522_B_MA` (2023-04-09) "$10000 (or $FFFF)"; AppleWin @ d3c98bae `$FFFF` | a T1 latch of `$0000` counts as `$FFFF` (T1CH `$6C` after ~$9301 cycles) |
| A | mb-audit #9 (2021-09-05) | IER reads bit 7 = 0 |
| A + D | mb-audit #9 (2021-09-05); AppleWin @ d3c98bae | T2 reads `$00FF` |
| A | [mb-audit v1.4C on hardware](https://github.com/tomcw/mb-audit/issues/9#issuecomment-1501524138) | Test 13:F0:00 read masked IFR `$E0` versus expected `$C0`. IFR.T2 was set by the time of the read. |
| A | mb-audit #9 (2023-04-10) | IRA reads `$00`: an AY register read returns `$00` |
| D | AppleWin @ d3c98bae | IRB reads `$00` |
| F | — | the continuous period (no measurement); whether T2's interrupt is late too (AppleWin @ d3c98bae makes it so; T2 cannot be read on the card); what mb-audit's skipped T6522_C, T6522_9 and T6522_10 would show |

The [v1.4C test](https://github.com/tomcw/mb-audit/blob/72160e6265ece19a2797091664173cb6c9e49a0d/chip-6522.a#L4011-L4046) enables both interrupts, loads T1 with `$0234` and T2 with `$0000`, then [waits for T1](https://github.com/tomcw/mb-audit/blob/72160e6265ece19a2797091664173cb6c9e49a0d/chip-6522.a#L3891-L3897) before sampling IFR. T1 alone accounts for bit 7. The [MEGA Audio test table](https://github.com/tomcw/mb-audit/blob/3b6eb43f/chip-6522.a#L1002-L1030) skips tests 9, C and 10, so a stock run leaves those questions open.

**What would settle the [F]**: record the firmware revision. Enable only T2 in IER and clear pending flags. Repeat the same T2 load with a single IFR read at successive cycle offsets around expiry. Compare bit 5 with the IRQ pin timed from the T2 high-byte write. For continuous T1, measure successive IRQ edges while acknowledging each flag without reloading the timer. Include a zero latch and capture individual cycles to distinguish the two candidate zero periods.

## How the timer core stays untouched

The differences are data of the 6522 instance, `Via6522::Quirks` (`setMegaAudio`): an extra-cycle count added into the T1 line arithmetic, a zero-latch substitute, and four read masks. Their defaults are a 6522's (0, 0, $FF, $80, $00, $FF), so the Mockingboard A/C, Sound II, Phasor and Echo+ run the same arithmetic: no branch on the card in `advance()`. The diagnostic peek applies the same masks, so the panel shows what the guest reads. A session saves the card as kind 2 with identity `02` ([session format](../session-format.md)); an older build refuses that record.

Pinned by `mockingboard_megaaudio`: mb-audit's `DetectMegaAudioCard` (isrCopyA 2 on the A/C, 1 on the MEGA Audio), its `T6522_A`/`T6522_B` values on both, the read-backs, the snapshot, and the level French Touch saw: a T1-interrupt handler that de-jitters from the counter (DIX `loader.a`'s `.T1sync`) throws PAGE2 exactly one beam column later on the MEGA Audio.
