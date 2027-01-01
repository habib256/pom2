# Host pacing: the law, the sound, what a program can see

What must the speed menu, slow motion, MAX and pause change, and how does each sound source and timer obey?

Files: `src/HostPacing.h`, `src/EmulationController_Clock.cpp`, `src/StockTimeline.h`, `src/AudioMix.h`, `src/Keyboard.h`, `src/PrinterMechanism.h` (`MachineTimeDevice`), `src/CassetteDevice.*`

The fan-out of the clocks: [clock-threading.md](clock-threading.md#clock-sources).

## The law

*Owner's ruling, 2026-11-30: "the time of the WHOLE universe of the machine and its peripherals is modified by the time
multiplier or reducer."* Seen from inside the machine, nothing distinguishes a ×2 universe from a normal one.

| Term | What | Effect |
|---|---|---|
| **Host pacing** (k) | speed menu ×2/×4/×8, `--speed`, slow motion 50 %-0.1 %, MAX / `--cpu-max`, pause (`setMode(Stopped)`, which also suspends the audio bus) | scales or stops the 6502, every card, timer and crystal, the drives, the beam, the cassette, the printer, every sound in tempo AND pitch. Same program, same state after the same emulated cycles. Never saved |
| **Accelerator** | Zip Chip, FASTChip //e, TransWarp, //c Plus's 4× | machine state, saved. Only the 6502 runs faster; sound chips, timers, crystals, drives and printer keep rate, pitch and tempo |

They multiply: an accelerator at ×4 inside a ×2 universe is a 6502 at ×8 of real time with everything else at ×2, and the guest
still sees a CPU four times faster than its peripherals.

**The test for any time base**: "could a program tell ×2 from ×1 with it?" If so it breaks the law, unless it lies outside the
machine or is host plumbing no program can read ([below](#outside-the-law)). Disk turbo is neither term
([clock-threading.md](clock-threading.md#modes)).

## Sound

What one hears under pacing k is the ×1 machine played k times faster, like a tape played fast.

**One mechanism** (`HostPacing.h`): a source renders in EMULATED time (its chip on the machine's own clock, its events stamped in
emulated cycles), and k enters only where emulated time becomes host samples: a cursor advancing k emulated sample periods
per host sample, or equivalently a render rate of `host rate / k` (`pacedRenderRate`).
k = `hostPacing(setCpuClock, setMachineCpuClock)`, computed by that one function everywhere; the controller hands the drive
sounds the same ratio (`setHostPacing`). Nothing stored in a card's state or a session record depends on k.
If dividing the clocks produces zero or a non-finite result, the source uses
x1. When changing video standard, the frame budget is capped before integer
conversion, including the stock and fallback budgets.

| Source | Where k enters |
|---|---|
| Speaker, cassette monitor | convert at the paced clock |
| Mockingboard, Phasor, MEGA Audio and Echo+ AYs | generators clocked at k × the bus clock, like their replay cursor |
| SSI263s (formant and native voices included) | render at the host rate over k |
| Porte Parole | resamples its 48 kHz stream to the host rate over k |
| S.A.M., A.L.F. | stamped on a stock axis at the machine clock, replayed at the standard × k (`StockTimeline.h`) |
| Drive noise | samples played k × faster, steps classified in machine time |
| ImageWriter | mechanism and noise on the machine's time, stopped on pause, unchanged by an accelerator |
| Cassette's audio-file deck (a host player for a file the machine does not read; owner's ruling, 2026-11-30) | `CassetteDevice::setHostPacing` reads k decoded frames per host frame, interpolated: tempo and pitch |

**In HOST time on purpose**: the DC blockers (the host's coupling: in emulated time a slow-motion step would hold its level for
minutes), the mute / volume ramps, the backlog leads, the level meters.

**When k is exactly 1.0**: at ×1 (a budget of one video frame), under MAX, and past ×16 (`kHostPacingSoundCeiling`,
`budgetIsUnpaced`: a budget of more than 16 frames of the standard in force reaches the clocks as MAX does; owner's decision,
2026-12-03). The two clocks are then one number and every source is bit for bit its ×1 self. MAX and the turbo are
uncapped, so the real factor is unknown; past ×16 it is known but not rendered, since emulated time at k costs k times the
work, for tones far above hearing.

**The backlog rule** is the one place where what one hears departs from the law (the guest cannot tell): a source plays at the
pitch of k and drops what the host cannot play in time. The speaker purges past its lead, the AY cursors re-anchor when
starved, the Porte Parole and the Echo+ trim to 50 ms, the S.A.M. and A.L.F. snap forward past two leads.

**Under MAX and past ×16 the machine is silent** (owner's decision, 2026-12-28: torn pieces are no use). `muteUnpacedSound` sets
`AudioDevice::setMachineMuted`; the mix law (`AudioMix.h`) scales the machine's sources to 0 over 5 ms while still calling
them, so their queues drain and leaving MAX starts clean. The AY Keyboard and the SFX preview stay audible, the user's own
mute is untouched, a WAV recording holds the silence.

**Quality at the ends.** For k > 1 a host sample spans k times the emulated time, and every source integrates it: the AYs' and
SN76489s' box over their ticks, the DACs' box over the cycles, the speaker's oversampled sinc; the SSI263 recorded / native
voices, the TMS5220 and the MEA8000 average where they pick at ×1. So a note keeps its ×1 purity one or two octaves up. What ×4 pushes past the host's Nyquist (an AY note above
~5.5 kHz at ×1) aliases about as an ×1 note above 22 kHz does, about -10 dB. At 0.1 % everything is ten octaves down:
inaudible, finite, no level held.

## What a program can see

Every time base the guest can read runs on the machine's cycles.

- **ImageWriter**: a `MachineTimeDevice` the CPU thread advances by beam cycles; BUSY / ACK drop on the same emulated cycle at
  any pacing. [printer-imagewriter-pacing.md](printer-imagewriter-pacing.md).
- **Keyboard auto-repeat** (`Keyboard.h` § Auto-repeat), on the beam's clock; the host's `GLFW_REPEAT` never reaches the machine, and a
  recording made at ×1 replays at ×2 to the cycle:

  | Machine | First repeat | Evidence |
  |---|---|---|
  | //e | third 16-frame edge after the press, then every 4 frames | [B] Sather, *Understanding the Apple IIe* pp. 3-17, 3-19, 7-15 |
  | //c, //c Plus | fourth edge | [B] IIc Technical Reference Fig. 11-17 / 11-26 |
  | ][, ][+ | never | [B] Apple II Reference Manual 1979 p. 6-7: the REPT key, which POM2 does not have |

  Only a character a held key typed repeats; an injected one (`KeySource::Injected`) arms nothing
  ([state-input-recording.md](state-input-recording.md)). With A held and B tapped, B
  repeats: the repeat ends when the last typed key comes up ([B] Sather Fig. 3.8; Apple drawing SK3518-00). Pinned by
  `paste_smoke`.
- **VSDrive / ADTPro server**: a `SerialMachinePeer` paced in machine cycles. [adtpro-vsdrive.md](adtpro-vsdrive.md).
- **Cassette** (`Memory::cassetteAdvanceCycles`): the program tape counts beam cycles, so an accelerator neither plays it fast nor
  records a SAVE's pulses long.
- **An accelerator's change of speed** ends the slice at the instruction that makes it
  ([why](clock-threading.md#clock-sources)). **Trap**: sampling on a fixed grid is pacing-invisible too, but lags an enable by up
  to a chunk (4096 cycles; `zip_chip` catches it).
- **A Z80 card holding the bus** (SoftCard, ALS) runs in its smallest steps while a speed can change (`Memory::speedMayChange`), and
  its own access ending a slice is honoured the same way (`Memory::takeSliceEndRequest`).
- **Fractional carries** (the SoftCard's and the ALS's accelerated-cycle carry and bus position, the SoftCard II / Applicard /
  Premium T-state debt, the slot bus dividers) advance only at the machine's own points, one instruction or one access, never at
  a slice or tick boundary: a host cut must add no term to their sums. The Workstation card's are integer.
- **The IWM's drive-disable pulse** runs on the 4096-cycle grid of the absolute counter, every chunk ending on it.
- **Echo+ TMS5220 record** (`EchoPlusTMS5220Card::appendSessionState`): the PSG synthesisers' generator state, the host-sample phase
  and the DC blockers advance once per HOST sample, so a session writes them neutral (the rewind form keeps them, for
  continuity). The TMS5220's 8 kHz steps, whose TALK STATUS and BUFFER LOW / EMPTY the guest reads, are counted in machine
  cycles alone; the host pass only reads where they fell.
- The Porte Parole's REQ (`advanceClocks`) and the SSI263's A/!R and IRQ (`Ssi263::advance`) run on the machine clock; their host
  resamplers are not in their records.
- **The Passport MIDI's `.mid` file** is timed at the machine clock, the live port at the paced one.

## Outside the law

- **The outside world keeps its own time**: a clock card's calendar date (ThunderClock, No-Slot Clock: it moves on under pause, as
  the date on the desk does); a real network or serial peer (the SSC's socket, the Uthernets' sockets and NAT, FujiNet); a host
  MIDI synthesiser's pitch (its tempo follows k); the hand on a joystick or mouse (the 558 timer that reads a paddle counts
  stock cycles); host UI such as the kiosk menu's navigation repeat; the AY Keyboard and SFX tools.
- **Host plumbing no program reads**: the floppy and block-device autosave's "~1 s after the drive goes quiet", the rewind ring's
  history length, the audio device's buffers.

## Tests

| Test | Pins |
|---|---|
| `pacing_invisible` | every catalog card, the same program, the same cycles at ×1, ×0.5, ×2, ×4, 10 % and MAX: byte-identical session captures and outputs (printer spools, serial bytes, MIDI with its stamps); an accelerator inside a ×2 universe; PAUSE, under which nothing moves; time cut adversarially (single-instruction slices, a budget changing every tick through primes) |
| `host_pacing_law` | every source at ×0.5/×1/×2, an accelerator, ×1 with one clock against two, 0.1 %, the printer, the deck |
| `device_clock_fanout`, `audio_mix_law` | the ×16 ceiling, the silence under MAX |
| `floppy_sound_smoke`, `mockingboard_audio_quality` | drive noise; purity at ×4 |
