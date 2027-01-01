# S.A.M. 8-bit DAC, and the MEGA Audio's four DACs

How does the S.A.M. card turn writes into sound, and how is the MEGA Audio's four-DAC variant wired?

Files: `src/SamCard.h/.cpp`, `src/Dac8Audio.h/.cpp`, `src/StockTimeline.h`. The MEGA Audio's AY half: [audio-megaaudio.md](audio-megaaudio.md).

## S.A.M. (`SamCard`, Don't Ask Software)

[A] by photos of a real card (`SamCard.h`): a 74LS273 latch, an MC1408-8 DAC and an amplifier.
Any access to `$C0n0-$C0nF` latches the data bus into the unsigned 8-bit DAC; no ROM, nothing in
`$Cn00`/`$C800`. R/W does not reach the board, so a READ latches the floating bus it answers with
(MAME's `a2sam.cpp @ mame0289` has writes only). The S.A.M. software computes the speech on the
6502 and streams it to the port, so the card's fidelity is the write timing.

- **Level**: MAME `DAC_8BIT_R2R` (`sound/dac.h:237 @ mame0289`): `dac_mapper_unsigned` maps
  code/256 onto `[-1, +1]` (`dac.cpp:28-33 @ mame0289`, `:77-78 @ mame0289`), routed at 0.5
  (`a2sam.cpp:56 @ mame0289`): `level = 0.5 · (2·code/256 − 1)`.
- **emuCycles**: each write is stamped with the bus cycle counter plus the in-flight
  instruction's cycle (`SamCard::deviceSelectWrite`), queued, and rendered by `Dac8Audio` as the
  exact time-average of the zero-order-held level over each output sample's CPU-cycle span (box
  filter). The cursor follows SpeakerDevice's rules: trail by 100 ms, snap forward on a resume,
  snap back after a resynced stall. `setCpuClock` comes through the usual slot fan-out.
- **Stock timeline**: writes are stamped on the unaccelerated bus clock's axis, `StockTimeline.h`
  (the A.L.F. stamps by the same rules).
- **Under the speed menu**: the stock axis is emulated time. Its slope is the standard over the
  MACHINE clock (`setMachineCpuClock`) and the DACs replay it at the standard times the pacing k
  (`HostPacing.h`), so x2 is the x1 speech twice as fast and an octave up. **Trap**: a slope
  taken against the paced clock sounds right here (a DAC level has no pitch of its own) and
  wrong on the A.L.F.
- **DC**: an idle DAC sits at code `$00` (−0.5); a first-order DC blocker with SpeakerDevice's
  pole keeps that off the mix. Tests disable it.
- **Mixer**: `AudioCoordinator::CardKind::Sam`, per-slot keys `sam_slotN_volume` / `_muted`,
  shown as "S.A.M.".
- **Snapshot**: none on purpose: nothing a program can read back, and the next sample restores
  the level.

Pinned by `sam_card` (levels; writes at cycles 1000/1015/1030 landing in samples 100/101/103 at 10
cycles per sample, the mid-sample average; the bus path through a real 6502; DC decay; reset).

## The MEGA Audio's four DACs (`megaaudio_sam`, `SamCard::Variant::MegaAudio`)

[B] *MEGA Audio User's Guide* v0.01 p. 7: "The S.A.M. card have one DAC assigned on address C0XH …
H is a any address from 0..F … MEGA Audio have 4 DAC's independently assigned to C0X0..C0X3
therefore you can make 4 audio shapes in same time – 4 channels of S.A.M."

A catalog key and not a setting of `sam`, by the rule `megaaudio` follows: four latches instead of
one is a different bus. The same class, four `Dac8Audio`s, one native-stereo source (`QuadSource`),
the four replayed over ONE cursor (`Dac8Audio::fillTogether`). **Trap**: anchored apart, two DACs
replay one bus cycle up to a frame apart.

The guide's programmer's reference is "by request", so the open points are settled by the software
written for the card, Drum8 (Riccardo Macri, 2017-18), which the guide itself names:

| Grade | Source | Decision |
|---|---|---|
| B | guide p. 6 | four DACs at `$C0n0-$C0n3` |
| B | Drum8's author on the card (blog.juicylizard.com, "Drum8 – Apple II 8-bit drum machine"): "the DAC outputs are mixed in hardware to left/right/left/right so we have stereo"; "the DACs are panned hard left/right" | DACs 0 and 2 hard left, 1 and 3 hard right |
| D | his AppleWin fork github.com/rmacri/applewin @ d69d7832 (`SAM_4DAC`): `samdata[addr & 0x3] = d;`, `samsumL = samdata[0] + samdata[2]; samsumR = samdata[1] + samdata[3];` | `$C0n4-$C0nF` mirror the four by A0-A1; each DAC at the S.A.M.'s level, two summed per side |
| C | Drum8 V2.00 (`DRUM8V2-ProDOS 2.4.dsk`, sha256 496c84b5…): its README, "a 1 if you have a 4-DAC card like the MEGAAudio"; the four-DAC mixer holds four `STA $C0D0` (slot 5), each after its own LDA/ADC pair; [E] their low bytes presumably patched to `$D0-$D3` by the slot setup, not run | what software expects |
| F | guide p. 13, OUTPUT: "for example S.A.M. outputs only in right channel with this option turned ON" | not reconciled with DAC 0 = left; POM2 follows the author who programmed the card. The card's mono setting is not modelled |
| F | none | the `$C0n4-$C0nF` mirror on the card itself; the analogue level of the mix |

**What settles the F** (a request to a MEGA Audio owner): store a square wave to `$C0n0` alone and
say which speaker sounds; then the same to `$C0n4`, `$C0n5`, `$C0n8`, `$C0nF`: does each sound, and
on which side.

**The original S.A.M.'s software still plays**: it stores to `$C0n0` ([B] S.A.M. Owner's Manual:
"STA, STX, or STY $C0N0"), DAC 0, on the left.

**The four latches are saved** (snapshot blob `SAM4` + version + four codes, session kind 17 with
identity `01`), and a restore re-holds each DAC on its latch with the DC blocker settled
(`Dac8Audio::resetHolding`): with four voices, a DAC holding a level while another plays is the
ordinary case. The original S.A.M. keeps its audio-only contract (empty blob, identity empty).

Pinned by `sam_megaaudio`: the decode and its mirror, four voices stamped through a 6502, the
L/R/L/R sum and the mono fold, a one-DAC program, the strict snapshot, the session round trip with
refusals.
