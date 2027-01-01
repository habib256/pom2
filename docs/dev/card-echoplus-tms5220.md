# Street Electronics Echo+ (`EchoPlusTMS5220Card`, catalog `echoplus_tms`)

How does the real Echo+ decode its TMS5220C and AYs, and how is its sound made?

Files: `src/EchoPlusTMS5220Card.h/.cpp`, `src/EchoPlusTMS5220Snapshot.cpp`, `src/EchoPlusSpeechFilter.h`, `src/Tms5220.h/.cpp`, `src/Tms5220Tables.h`.

The 1984 stereo board. Source: [A] markadev's traced schematic (`EchoPlusTMS5220Card.h`).
MAME's `a2mockingboard.cpp @ mame0289` selects the AYs on high, decodes `$C0n0` alone and
answers the status on every read: not followed.

| Address / pin | Function |
|---|---|
| `$C0n0-$C0nF` | the TMS5220C (no address line reaches it) |
| `$Cs00-$CsFF` | one 6522 VIA, mirrored throughout |
| PB0 / PB1 | BC1 / BDIR |
| PB2 | reset, active low |
| PB4 / PB3 | select the left / right AY, **active low** (AY-3-8913 pin 24, /CHIP SELECT); both low reaches both chips, which is how Mockingboard code plays; an undriven select counts as low ([F]) |

Only an AY READ drives VIA port A; any other strobe floats it high.

## The speech port

A flip-flop inverts the chip's /RS after each read, so a read of `$C0nX` alternates between
the undriven bus (`$FF`) and the status; Ctrl-Reset puts it back to the first. Street's
drivers read twice. A write is held in a latch until /READY: a byte sent to a full FIFO goes
in when a byte leaves, and a second one sent meanwhile replaces it. Both states are in the
rewind witness.

## The TMS5220C

`Tms5220.cpp` ports MAME's TMS5220C interpolation, chirp/noise excitation, 10-stage lattice
and analog DAC clipping. The 16-byte FIFO starts at the ninth byte and advances at 8 kHz
independently of the host audio backend.

- [B] The [TMS5220C checks](../audits/sources-research-2026-12-28/decisions.md#echo-and-the-tms5220c)
  cover fixed and per-frame rates, speech fields, interrupts and reset.
- A stop code ramps down to the frame boundary. Exhausting the FIFO drops Talk Status at the
  last bit, even within a coefficient. Both exits purge the FIFO and restore command writes.
  The chip then reports `$60`, seen as `$7F` on the second port read.
- [A] The speech interrupt pin is unwired. Echo+ has no external VSM, so ROM reads float high.
- [D] Command writes use MAME's immediate host interface. [F] Physical /WS-/READY delays
  remain open.

## Audio

Both AYs use the shared band-limited synthesis core. CPU-cycle stamps drive sample
production.

| Item | Value |
|---|---|
| Crossfeed | each AY also reaches the other side at 68/200 (-9.4 dB) |
| Speech | centred, through the board's low-pass (3.86 kHz, Q 0.49, `EchoPlusSpeechFilter.h`) |
| Balance of speech and AYs | tuned ([F]): the board's resistors suggest about half as much speech |
| PSG high-pass | MAME's default 20 Hz speaker high-pass on each PSG side (`ay::DcBlocker`, as on the Mockingboard and the Phasor); not on the TMS5220 output |
| PCM queue | 8192 samples, takes no more while full (turbo); the audio callback trims a backlog past 100 ms to its newest 50 ms, and never advances hardware |

VIA and AY clocks stay at the standard slot clock under acceleration. Under the speed menu's
pacing k the host samples stay one per `1 / host rate` of paced time, so each spans k times
the machine's time: the AYs advance k times as many ticks per sample and, for k > 1, the
TMS5220's 8 kHz steps are averaged over the sample instead of picked. The whole card is the
x1 card played k times faster, pitch and tempo. Mixer volume/mute settings are per slot.

No physical board audio capture or independent analog output calibration is claimed.

## Snapshot (ETS v2)

Preserves FIFO bits, interpolation/filter latches, VIA state, AY registers/generators and
fractional clocks, plus a `DC` extension tail with the PSG high-pass history, ending on the
sample rate again for the session loader (a blob without it restores a clean filter). Before
that rate, an `H` record holds /RS, the held byte and the speech filter, written only when one
of them is not idle: an idle card's blob is byte for byte the 1.3.3 one. The host PCM queue is
discarded on restore. The ETS v1 provisional hardware map is not reconstructed.

Tests: `tms5220`, `echoplus_tms5220`, `card_snapshot_state`, `card_snapshot_contract`,
`audio_coordinator`.
