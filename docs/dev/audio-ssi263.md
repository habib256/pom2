# SSI 263 speech chip: registers, requests, timing, evidence

What does `pom2::Ssi263` do on each register access, when does it request the next phoneme, and on what evidence?

Files: `src/Ssi263.h/.cpp`, `src/Ssi263PhonemeData.h/.cpp` (phoneme table and recordings). How the sound is made (three voices, ROM, PCM grid): [audio-ssi263-voices.md](audio-ssi263-voices.md).

Silicon Systems Inc. SSI 263A phoneme speech synth, one chip model shared by:

| Card | Window | A/R pin goes to |
|---|---|---|
| `EchoPlusCard` ([card-echoplus-ssi263.md](card-echoplus-ssi263.md)) | `$Cs00-$Cs04` | the slot IRQ |
| `MockingboardCard` `Variant::SoundII` ([card-mockingboard-soundii.md](card-mockingboard-soundii.md)) | every A6-set address (`$Cs40-$Cs7F`, `$CsC0-$CsFF`), register = A0-A2 | **VIA2**.CA1, the second 6522 |
| `PhasorCard`, two chips ([card-phasor.md](card-phasor.md#speech-two-ssi-263ap)) | A6 / A5 | slot IRQ (native) or VIA CA1 (compatibility) |

## Registers

```
$00 DURPHON  bits 7:6 = mode (00=IRQ disabled, 01=frame imm. infl.,
                              10=phon. imm. infl., 11=phon. trans. infl.)
             bits 5:0 = phoneme code (0..63; 64 on the data sheet's chart, 62 recorded takes)
$01 INFLECT  inflection value
$02 RATEINF  bits 7:4 = rate (not synthesized by the PCM model)
             bits 3:0 = I11 (bit 3) and I2-I0
$03 CTTRAMP  bit 7    = CTL (1 = power-down/silent; 0 = run)
             bits 6:4 = articulation
             bits 3:0 = amplitude
$04 FILFREQ  filter clock of all the vocal-tract filters, XCK / (2 x (256 - FF)); $FF is silence ([A])
```

**FILFREQ decodes on A2 alone**, so registers 5-7 alias it ([B] SSI 263A data sheet,
1986 Silicon Systems Data Book pp. 1-87 to 1-92: its address is HI X X; [D] AppleWin's
`default:` under `SSI_FILFREQ`).

**Status.** Reading any register returns **bit 7 = the inverse of the A/R pin**
(Acknowledge / not Request): high while the chip is requesting the next phoneme.

**Phoneme table.** `Ssi263PhonemeData.cpp`'s table is AppleWin's `g_nPhonemeInfo[62]`
byte for byte, indexed by **code − 2** (`SSI263::Play`: code 0 is PA, the pause; code 1
maps onto entry 0, "missing this sample"); `phonemePcmIndex` is the map
(`ssi263_phoneme_map`).

## Requests and acknowledgement

| Write | Effect on the request (A/!R, IRQ) |
|---|---|
| `$00`-`$02` | acknowledges, de-asserts IRQ; INFLECT and RATEINF keep the repeat phase |
| `$03` raising CTL (0 → 1, power-down) | acknowledges and silences |
| `$03` otherwise, `$04`-`$07` | does not acknowledge |

- Phonemes repeat until replaced or powered down; a request stays asserted until
  acknowledged. Skipped complete periods are folded with integer arithmetic, not an
  unbounded loop.
- **Mode and IRQ latches.** A CTL falling edge latches the function and IRQ enable from
  DURPHON. DUR=00 disables IRQ without changing the previous function; later DURPHON
  writes while running do not alter these latches.
- **Power-on** follows AppleWin's observed default: DURPHON=$C0, FILFREQ=$FF, CTL=1. The
  first CTL=0 starts the loaded pause and enables requests, so a detector can await an
  IRQ without first writing DURPHON.
- **CTL H→L** (power-down exit) speaks the loaded phoneme without bumping
  `phonemeWriteCount`. The duration counter runs on through power-down and neither edge
  restarts it: [A] a real Phasor timed by tomcw (AppleWin issue #1302, program GH1302),
  whose readings $3FDED / $3FDD7 a replay gives to the cycle where a restart gives
  $4003C; AppleWin and Appletini restart ([D]). [F] a DURPHON written in power-down starts
  its period at the write, unmeasured. Pinned `ssi263_smoke`.
- **Trap: D7 is not the IRQ.** With IRQ disabled, D7 still reports completion, but Sound
  II's VIA2.CA1 does not latch (AppleWin's `SetSpeechIRQ()`): mode 00 does not set
  IFR.CA1. To poll VIA IFR, enable SSI IRQ and leave VIA IER.CA1 disabled.

## Period

The data sheet's, for every voice: 4096 x (16 - R) x (4 - D) XCK periods (frame mode
D = 3), as **sixteen slots** of 256 x (16-R) [x (4-D)], each timed with the rate live
when it is loaded. It is not the PCM frame count. A DURPHON-then-RATEINF driver
therefore gets the new rate within the same phoneme. An active CPU clock change rescales
the remaining cycles to preserve real time. The timer counts the machine clock
(docs/dev/clock-threading.md § Clock, worker thread and clock sources), so the guest never sees the speed menu. The arbitrary
DirectSound lead-out and host-buffer latency of AppleWin are not added to guest IRQ
timing.

## Warm reset

| Card | On Ctrl-Reset |
|---|---|
| Phasor, SSI263 card | PD/RST low: CTL set, A/R released, every other register KEPT ([B], pin table). The older P silicon's reset quirk is not implemented. [F] Whether the SSI263 card wires pin 18 to the bus RESET (`EchoPlusCard::onReset`) |
| Sound II | the bus RESET does not reach pin 18: [A] on a ReactiveMicro Mockingboard C with an SSI263AP the phoneme goes on after Ctrl-Reset (tomcw, mb-audit issue #36); [F] Sweet Micro's own card |

Sound II: Ctrl-Reset resets its VIA/AY pair but preserves speech registers, repeat phase,
D7, queued stores and the shared audio cursor. VIA IFR/IER clear independently; a retained
SSI request does not fabricate a new CA1 edge. `SlotBus::reset(true)` invokes
`onPowerCycle()` on cold boot / boot-from-slot, resetting speech and clearing the
expansion-ROM latch; other cards default to their existing reset hook. This policy is the
board's: it claims nothing for the Phasor or the SSI263 card. `ssi263_speech_timeline`
compares uninterrupted audio twins at 22.05/44.1/48 kHz across consecutive resets and a
queued phoneme change, checks the next request boundary, and verifies cold silence.

## Pin table (re-audited 2026-11-29)

Sources:

- the **SSI 263A data sheet** [B] (Silicon Systems, 8 pp., mirrored at
  `downloads.reactivemicro.com/Electronics/Speech/SSI-263A Data Sheet.pdf`, with v2 and
  the Programming Guide beside it);
- **AppleWin** [D] `SSI263.cpp`, `SSI263Synth.cpp`. POM2's chip emulation is independent
  code modelling the protocol; the native voice is the one port;
- **Appletini ONE** [D] (`github.com/hasseily/appletini-one` @ `d225b751`, GPL-3.0, Henri
  Asseily's FPGA card, the origin of AppleWin's new code), whose
  `docs/SSI263_CAPTURE_COMPARISON.md` reports a recording of two real SSI 263 AP chips on
  a Phasor rev E ([A] as reported; the WAV is not public).

| Upstream | What | Taken here? |
|---|---|---|
| AppleWin `6c579da5bd94` | Recorded-phoneme PCM path (`Update()`, `SSI263Phonemes.h`), DUR grouping, AMP truncation | **Yes**, still pinned here for the *recorded* voice. AppleWin deleted it at `3f2fe6612d`. |
| `6c579da5bd94` → `3f2fe6612d` | Ack rules (writes to 0-2 and CTL=1 clear D7/IRQ; 3 with CTL=0 and 4-7 do not), CTL H→L latching DR1:DR0 (DR=00 keeps the mode, disables A/R), D7 on any read, phonemes repeating until replaced, routing (`SetSpeechIRQ`, `SetCardMode`) | **Yes**, re-read at `3f2fe6612d`, unchanged; [A] tomcw checked these on real cards (AppleWin issue #175, mb-audit T263_5 to T263_9); [B] agrees where it speaks (DR=00 "disables A/R output only", modes "when CTL is changed from one to zero", "register address bits are ignored" on read). |
| `3f2fe6612d` (PR #1536) | Response timing as **sixteen slots** of 256 x (16-R) [x (4-D)] XCK, R live at each reload, a RATE write on a boundary feeding that reload | **Yes** (`Ssi263::rescaleForRate`). The data sheet gives only the whole period; Appletini's `ssi263_response_timing.sv` has the same counters. |
| `3f2fe6612d` | A request on the very tick of an acknowledging write is dropped ("an ACK on this same cycle must not latch an interrupt") | **Not taken.** A one-cycle coincidence; it needs the request held pending across the card's sync, which none of the three host cards models. |
| `3f2fe6612d` | `ResetState(false)` on an AP: DURPHON = $C0, INFLECT = RATEINF = 0, FILFREQ = 0, CTL = 1 | **Not taken, deliberately.** [B] data sheet pin 18: PD/RST "silences audio output … without disturbing register contents"; CTL "is also set high when the PD/RST pin is brought low". Appletini `d225b751` keeps the registers too. |
| `3f2fe6612d` | `Reset()` on a Mockingboard resets an AP on Ctrl-Reset "until confirmed" (header: "TODO: Confirm that CTRL+RESET is not connected") | **Not taken.** POM2's Sound II keeps speech across Ctrl-Reset (Warm reset, above). Do not cite `6c579da5`'s header ("not connected") for it: its own `Reset()` reset the AP anyway. Settled by: a scope on pin 18 during Ctrl-Reset. |
| `3f2fe6612d` | `SSI263Synth`: the chip computed from its parameter ROM and the SC-02 prototype circuit | **Yes, as a third voice** (`Ssi263Native.h/.cpp`), the table read from `roms/ssi263a.bin` instead of upstream's embedded array. Not taken: its own sample clock (48 kHz then resampled; POM2 samples the reconstruction latch at the host rate), its serialised synth state (POM2 rebuilds it from the registers on a restore, as for the formant voice), the SC-01 surrogate. |
| `3f2fe6612d` | Power-on: FILFREQ = $FF (GH#1302, observed), CTL = 1, DURPHON $C0 | **Yes.** |
| Appletini `d225b751` | 2026-10-06 capture: a DURPHON written while D7 is low does **not** restart the response counter on the real chips (D7 rose 30-40 ms after the write, not a full period) | **Yes, for the case captured** (`Ssi263::write`): a DIFFERENT phone written while D7 is low, at the same effective duration and with no rate change in the period, keeps the pending deadline. Anything else still restarts, [F]: the same document says it "does not yet identify a unique counter/latch implementation"; AppleWin and Appletini restart always. |
| MAME `ba60c481b5` (2024-01-07) | `src/devices/sound/ssi263hle.cpp` | **No.** A placeholder that maps the 64 phoneme codes onto a Votrax SC-01A, "completely wrong" by its own account, there only to give Thayer's Quest audio. No usable MAME reference exists. |

## Snapshot

The SSI snapshot is 31 bytes, the last one the latches (30 in the older form). Sound II
uses MBS v3, the SSI263 card EP v2; the Phasor's is on [its page](card-phasor.md). Readers
retain MBS v1/v2 and EP v1: missing latches are reconstructed from the old DUR-derived
policy, and a completed legacy one-shot timer starts a new repeat period; the lost
phase/function cannot be recovered. Old snapshots keep their stored CPU countdown / source
offset. Truncated new envelopes are rejected before any chip changes. Pinned by
`ssi263_smoke`, `ssi263_speech_timeline`, `mockingboard_smoke`, `echoplus_card_smoke`.

## Tests

| Test | Pins |
|---|---|
| `ssi263_smoke` | request boundary, mid-phoneme clock changes, CTL edges, squelch paths |
| `ssi263_phoneme_map` | the code map and the recorded voice's PCM grid (voices page) |
| `ssi263_speech_timeline` | a future CTL frame-mode change reaches audio at its stamp; warm and cold reset |
| `ssi263_native`, `ssi263_rom_refresh` | the native voice and its ROM (voices page) |
| `phasor_speech_cases.cpp` | the Phasor's two chips |
