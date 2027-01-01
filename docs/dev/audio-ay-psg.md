# AY-3-8910 / 8912 / 8913 synthesis

How POM2 renders the AY chips, what the dies say, and how an 8913 differs from an 8910.

Files: `src/AyPsgSynth.h`, `src/Ay3_8910.h`, `src/AyEventRing.h`, `src/Mockingboard.cpp`, `src/PhasorCard.cpp`

The generators, mixer and band-limiting in `AyPsgSynth.h` are shared with `PhasorCard`. Clocks, k and the card's wiring: [audio-mockingboard.md](audio-mockingboard.md#clocks). Placement: [stereo bus](audio-device.md#stereo-bus).

## Threads

Synthesis (both voicings) runs on the audio thread inside the inner `AudioSrc`. The CPU queues every register write with its emuCycles stamp (`AyEventRing`). The callback takes the due events under `mtx` (plus a 32-byte snapshot of both banks, only to seed its own `liveRegs` on the first fill and after a timeline break), releases, and synthesises lock-free while replaying them. `AyEventRing` is a fixed-capacity ring allocated once, because a `std::deque` calls the allocator on the realtime thread at every block boundary. The Phasor replays its own `ayEvents_` the same way (`phasor_timeline`).

## Properties the audio path depends on

- **Band-limiting.** MAME's stream runs on the chip's clock/8 grid (`ay8910.cpp:1298 @ mame0289`) and `src/emu/resampler.cpp` decimates. POM2 renders straight to the device rate, so `renderChipSample` **box-integrates** the mixer over the ~2.9 base ticks each output sample spans. Point-sampling puts 7 % of output power into inharmonic fold-back; integration gives 0.51 %. Cost: 0.67 % of a core per chip.
- **The event queue is a jitter buffer, not a chase.** The CPU worker publishes one video frame of writes per burst (17030 cycles NTSC, 20280 PAL); one callback covers ~5937. Un-rendered events STAY queued and the cursor runs two bursts plus the callback's span behind the producer's now (the later of `busNow_` and `latestAyEventCycle_`), re-anchored only when starved or caught up. Never set the cursor to `pending.back().cycle`: that is zero lag, and collapses ~90 % of writes onto the buffer edge.
- **A register write splits the sample it falls in.** `ay::integrateChipTicks` is the integral over N base ticks, un-normalised, and both render loops apply each event at its own sub-sample position (a volume-PWM digidrum is all CPU-driven edges). The Phasor keeps the whole-sample path for a clock-scale event. Pinned by `mockingboard_audio_quality::testPwmSubSamplePlacement`.
- **DC blocking.** The channel model is unipolar, so gating channels and changing volumes steps the offset. 2-pole Butterworth 20 Hz high-pass, one per side, matching MAME's default per-speaker filter (`src/emu/audio_effects/filter.cpp:39-44 @ mame0289`; `build_highpass` is the same file's, `DEFAULT_Q` `filter.h:53`). The filter is linear, so the mono fold-down is unchanged by having one per side. Output flushed to zero below 1e-30 ([why](audio-device.md#contract)). Pinned by `mockingboard_audio_quality` (`testDcBlockerSettlesToZero`, `testCardSilenceIsExactZero`).
- **Stereo placement.** Chip 0 → left, chip 1 → right, `/3` per side (MAME `a2mockingboard.cpp:161-165 @ mame0289`). The Sound II's SSI263 is added to both sides at unity: MAME centres the card's speech chip (`:186-189 @ mame0289`) and there is one speech chip. The Phasor splits by VIA pair, `/6` per side.

## The 8910 die

[B] for the **8910**: deathsoft & lvd's gate model of a transistor schematic redrawn from 8910 die photos (github.com/lvd2/ay-3-8910_reverse_engineered @ cf8d14db, `rtl/ay_model.v`, GPL-3.0; read, not simulated unless said).

| Point | Die, and POM2 | MAME |
|---|---|---|
| Clock/8 counters, output T-flop, `>=` period comparators (tone and noise period 0 = 1), 17-bit noise LFSR `x^17 + x^14 + 1`, chip-select on DA7-4 = 0000, deselect on /RESET, level-sensitive bus latches | as listed | |
| /RESET | clears all sixteen registers, port latches R14/R15 included; [B] GI's 1982 Data Catalog p. 5-19 agrees ("will reset all registers to "0""). `Ay3_8910::reset`; observable only on the 4c's 8912 | keeps R14/R15 |
| Envelope period 0 | counts as 1 (16 clocks a step at EP 0 and 1, gate simulation) | twice the EP = 1 rate |
| Any R13 write | restarts the envelope's period (252-261 clocks to the first step at EP 16 whatever the old count, gate simulation) | leaves the counter running: a buzz bass's first step comes at a random phase |
| Tone match | clears the count and toggles once, a period lowered below the count included (`rtl/ay_model.v:975-1010`, simulated; [A] measured on a Sunsoft 5B, a YM2149F relative; [D] ayumi the same) | keeps the remainder and toggles by its parity: a period cut from 1000 to 470 at count 950 waits 460 ticks for an edge the chip makes at once |

- POM2 follows the die on both envelope points by the owner's ruling (2026-12-14). The 8913 die study (frozen-signal @189282fd) measures the restart on a real 8913.
- [B] GI pp. 5-21–22, Figs. 1–3 give the [ten envelope rows](../audits/sources-research-2026-12-28/decisions.md#ay-envelope-curves) for all 16 R13 codes; tests check the digital levels through the mixer on both voicings. [D] The internal step representation follows MAME `ay8910.cpp` at `mame0289`.

Pinned by `ay_mame_parity`.

## The AY-3-8913 (AUDIO-014)

Most Mockingboards after the first two or three models, the ReactiveMicro clones and the Phasor carry **AY-3-8913**s, the 24-pin 8910 without I/O ports. POM2 models two differences separately:

- **What it reads back**, `Ay3_8910::chip`. R7 reads `& $3F`, R14/R15 read `$0E`/`$0F`. [A] mb-audit #22 (tomcw, three boards); [B] GI 1982 Data Catalog pp. 5-19, 5-22 ("no ports are available on the AY-3-8913"). Slot cards default to 8913s and the Mockingboard 4c to 8912s.
- **How it sounds**, the *voicing*, `pom2::ay::Voicing` (`Ay3_8910.h`, modelled in `AyPsgSynth.h`). Setting `mockingboard_ay_voicing` = `8910` (default) | `8913`, for every AY in the machine (Mockingboard incl. 4c, Phasor, Echo+). Audio Mixer and Mockingboard panel ▸ *AY sound chip*; headless `--ay-voicing 8913`; per socket in code (`setAyVoicing(chip, v)`; unset follows the setting). A live change restarts the generators with the same registers and clock phase. Restoring generator state never changes the chosen model.

### The model

An 8910's counters fire when they reach *or pass* the period ([D] MAME `ay8910.cpp` @ mame0288 (27a8d9e8) :1077-1082, :1120). The 8913's fire on **equality**.

| 8913 item | Behaviour |
|---|---|
| Counters | tone 12-bit, noise 5-bit, envelope 16-bit; noise and envelope advance their output every second match |
| Period lowered below the count | waits for wrap |
| Period 0 | a full count |
| Envelope level | sampled one clock/8 tick later; a shape write cancels any pending change |
| Shape write ($0D) | resets both envelope timing stages, a rewrite of the same byte included |
| Reset | the three tone outputs high, the 17-bit XNOR noise register at zero |
| Relatching $0E or $0F | a read returns the address; without relatching, a read after a write returns the written byte. Its retention time is unknown |
| Snapshot | the envelope counter word stores the divider in bit 16, pending output in bit 17, generator identity in bit 18; the 8910 encoding is unchanged |

### The evidence

None of it measured by POM2: recordings and code by others, read and replayed.

| Grade | Source | What it shows |
|---|---|---|
| A | tomcw, AppleWin #1330 (2024-09-24) | mb-audit tone test: three channels at one period stay phase-aligned on an 8913, interfere on an 8910/YM2149 (setup writes ~262 cycles apart) |
| A | tomcw, #1330 + tomcw/Cybernoid #1 (2023-04-05) | Cybernoid's channel A, re-periodised every 20 ms (489 ↔ 205): on a real 8913 at 1 MHz it "decays to zero, then there's a new spike when the amplitude changes": a HELD level through the card's AC coupling, not a mute; far better at the Phasor's 2 MHz |
| A | tomcw, #1330 (2024-10-13) | periods $400/$440/$480 on the Phasor's two 8913s: each pair in sync; $400/$401/$402: plain beating on both parts |
| A | French Touch, fenarinarsa.com/?p=3183 (2024-05-19) | envelope basses "buggy" on every 8913 (SMS Mockingboard M, RM 2.1/2.2, RM Phasor, an 8913 in a 4C, an Arduino at 2 MHz); YM2149 and AY-3-8910 fine. Captures: the envelope frozen at a level for many tone cycles; "still the same" at 2 MHz |
| A | French Touch, YouTube `_qslugOY2Dw` | Digidream SID Voice Edition on one Mockingboard, 8913 and 8910 alternating every ~5 s |
| D | AppleWin branch GH1330-AY-3-8913 @ 0ebebf93 (2024-10-06, unmerged) | tomcw's theory: an R1/R3/R5 change MUTES the channel until a global 12-bit counter equals the period |
| D | MAME mame0288 `ay8913_device` | an 8910 with no ports; "AY-3-8913 die is unknown" |
| B | [frozen-signal](https://github.com/frozen-signal/AY-3-8913-REVERSE-ENGINEERED/blob/189282fd9980b2a4125757a6beede6ec7d6ad031/die-analysis/AY-3-8913-functional-reference.md), die 90-32120 001 @189282fd, functional reference and VHDL | the mechanism: equality comparators, two matches per noise shift and envelope step. The replay matches all 131,566 measured noise bits starting at the first high |
| B | Applied Engineering, Phasor manual v1.1 p. 26 | on the card's 8913s: tone period 0 "doesn't make sense unless you think of it as 4096", envelope period 0 is 65536: the full count of the equality model |

### Why equality and not tomcw's mute

The mute leaves no level for the AC coupling to spike on, and the real Cybernoid trace spikes at every volume change. Equality yields a held level, gives the lock-step after /RESET for free (it *is* the "global counter" while the periods are 0), and a gap that halves at 2 MHz.

Listening comparisons. They predate the corrections made from the functional reference (2026-12-13):

- tomcw's real-hardware Cybernoid recording (Cybernoid v5 disk, //e, Mockingboard slot 4, `--ay-voicing`), counting 20 ms frames with ≥4 edges, 4.95-5.75 s after the tune starts: POM2-8913 agrees with the real 8913 on 80 % of frames, tomcw's mute model on 55 %, the 8910 renders on 20-35 %; the 8913 render reproduces the burst-spike-spike pattern almost frame for frame.
- Digidream SID (DIX, //c PAL, corpus `dix-digidream-sid-iic`) against FT's video, 32-band spectra per 5 s window: in all 7 windows the voicing that matches the chip on screen is the closer one (margins 0.06-0.33 dB: a direction, not a fit).

**Open**: sub-clock races at a match, analogue DAC transients, French Touch's R7 = $FF observation.

Pinned by `ay8913_voicing` (the 8910 tick model hashed against the tree before the voicing, d5875c51; the 8913 gaps exactly) and `ay_music_export` (the card render and the VGM part byte).
