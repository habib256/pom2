# Hardware decisions from the December collection

The [source list](sources.tsv) gives the URLs and SHA-256 digests of the
local copies. [B] refers to the document cited, [C] to firmware behaviour
and [F] to outstanding measurements. The device tests run in POM2.
The [A] evidence comes from published captures and existing recordings.
No new measurements were made on a physical Apple II.

## SN76489 transfers and timing

[B] TI [SN76489AN data sheet](https://map.grauw.nl/resources/sound/texas_instruments_sn76489an.pdf)
and [SN76489A Applications Report](https://prof-80.fr/images/ChromaTrs/ChromaTrs/SN76489A_ApplicationsReport.pdf).
The documents describe the A part. The A.L.F. MC1 carries SN76489N chips.
We use the common programming interface and test both synth profiles.
The MC1 clock comes from the board. The report's 4 MHz is an example.

| Pass | Evidence [B] | Decision and check in `alf_music_card` |
| --- | --- | --- |
| 1 | Sheet §§5–6, report Ex. 2 | TI numbers bits from the left. `$A8 $13` selects tone 2 with divider 312. The low nibble arrives first. |
| 2 | Sheet §1, report Ex. 2 | At 4 MHz that gives about 400.64 Hz. Count 624 ticks of 16 clocks between rising edges. |
| 3 | Sheet §4 | The register address survives successive high-byte writes. Sweep all 1,023 nonzero dividers per tone using one latch per low nibble. |
| 4 | Sheet §6 | D6 of the second byte is unused. Both values must give the same divider throughout the sweep. |
| 5 | Sheet Table 1, report Ex. 4 pp. 5–6 | TI A0 through A3 weigh 16, 8, 4, 2 dB in that order. `$D2` selects 4 dB for tone 3 and `$F9` selects 18 dB for noise. Check all 16 codes on all four channels, including off. |
| 6 | Sheet §3 | The amplifier sums all four outputs. Test the magnitude for all 16 active subsets with distinct levels. |
| 7 | Sheet §6, report Ex. 3 | D3 of the noise latch is unused. D2 selects feedback. Verify all eight control codes with D3 set. |
| 8 | Sheet Table 3, report Ex. 3 | Fixed shift intervals are 512, 1,024 and 2,048 input clocks. Count shifts in both feedback modes. |
| 9 | Same two sources | Code 11 follows tone 3. Divider 37 gives one shift every 1,184 clocks, including with white noise. |
| 10 | Sheet §7, report p. 7 and MC1 schematic | A nominal 32 input clocks at two per bus cycle gives a 16-cycle load. Writes to an empty socket share the latch. Only a gap of 15 trips the collision counter in the 15/16/17 test. |

[B] The [scan of Table 3](https://map.grauw.nl/resources/sound/texas_instruments_sn76489an.pdf#page=3)
prints 00 for both of the first two rows. The [report, Example 3](https://prof-80.fr/images/ChromaTrs/ChromaTrs/SN76489A_ApplicationsReport.pdf#page=4)
orders NF0 NF1 as 00, 01, 10 from fastest to slowest. That resolves the
second row as 01. The existing reload values agree. Section 4 explicitly
describes successive frequency data bytes, strengthening the previous
[D] MAME `sn76496.cpp` at `mame0289` attribution for that case only.

[F] A scope on the N part would settle divider zero and exact READY
timing. A write during a shared-latch collision would need simultaneous
data, READY and output traces. The tests cover the diagnostic threshold.
No inference about the power-up latches, tap positions, output polarity
or absolute gain follows from the A report.

```sh
cmake --build build --target test_alf_music_card
ctest --test-dir build -R '^alf_music_card$' --output-on-failure
```

## AY envelope curves

[B] General Instrument, [AY-3-8910/12/13, pp. 5-21–22](https://downloads.reactivemicro.com/Apple%20II%20Items/Hardware/Mockingboard_A/Datasheet/AY-3-8913%20Data%20Sheet%20v2.pdf#page=5)
and [another scan of the same figures](https://amigan.yatho.com/AY-3-8910.pdf#page=5).
GI numbers registers in octal, so R15 is decimal 13 in POM2. Figure 1
has ten rows for sixteen codes. Two pairs of rows produce identical
levels. Figure 2 shows the two adjacent zeros where a falling ramp
turns upward. Figure 3 shows how to isolate the envelope by disabling
both sound sources.

The earlier check compared internal state against [D] MAME `ay8910.cpp`
at `a2b6ba2d`. The new `giEnvelopeCurves` test uses literal sequences
derived from the figures. Each ramp visits all sixteen levels, including
both endpoints. The table gives four successive cycles. Codes are hex.

| Pass | R13 | First | Second | Third | Fourth |
| --- | --- | --- | --- | --- | --- |
| 1 | 0–3 | fall | 0 | 0 | 0 |
| 2 | 4–7 | rise | 0 | 0 | 0 |
| 3 | 8 | fall | fall | fall | fall |
| 4 | 9 | fall | 0 | 0 | 0 |
| 5 | A | fall | rise | fall | rise |
| 6 | B | fall | 15 | 15 | 15 |
| 7 | C | rise | rise | rise | rise |
| 8 | D | rise | 15 | 15 | 15 |
| 9 | E | rise | fall | rise | fall |
| 10 | F | rise | 0 | 0 | 0 |

[B] One ramp takes 256 × EP input clocks. At eight clocks per POM2
tick this gives two ticks per unit of EP per step. The test samples
every tick on each channel for EP 1, 3 and 257, covering both bytes of
the period register. It compares the mixer result to the existing table
entry for the expected level. All 288 combinations pass without an audio
change. In a temporary build, flipping Attack for codes 0 and 4 or Hold
for codes 8–F individually made each of the ten checks fail at step 0
or 16 respectively.

[B] Page 5-21 also gives the nonzero tone and noise divisors.
`giDividers` checks tone periods 1, 2, 15, 255, 256, 257 and 4095 and
all 31 nonzero noise periods. `giMixer` covers all 64 source masks,
16 tone/noise input combinations and 16 fixed amplitude codes on A, B and C.
The checks run as part of `ay_mame_parity` or separately as follows.

```sh
cmake --build build --target test_ay_mame_parity
build/tests/test_ay_mame_parity gi
```

The [B] result covers the level sequence and cadence. Initial phase
on the 8913 uses the existing output delay described in `AyPsgSynth.h`.
[F] Measuring the voltage at each code under a known load on an 8913
would establish its DAC curve. These checks cannot calibrate that voltage.

## Echo+ and the TMS5220C

The 1984 board traced by [Mark Aikens](https://markadev.github.io/AppleII-RevEng/)
has a C part. These checks use the [TI TMS5220C manual](https://www.sprow.co.uk/bbc/hardware/speech/tms5220c84.pdf)
[B]. Page numbers below count PDF pages. TS means Talk Status, BL means
Buffer Low and BE means Buffer Empty. The first six rows failed against
`ab5bd8a5`. The last four preserve existing behaviour with focused tests.

| Pass | Evidence [B] | Decision and regression |
| --- | --- | --- |
| 1 | §§2.2.2, 2.3.2–3, Fig. 2-5 (11, 15–17) | STOP finishes at the frame boundary and purges the FIFO. `checkStopPurge` starts with 9 through 16 bytes, including a half-used first byte. |
| 2 | §2.3.3, Fig. 2-5 (16–17) | A ninth byte during the final ramp cannot start a second phrase. `checkStopRefill` repeats the transition across save and restore. |
| 3 | §2.2.4 (11–12) | The last bit raises BE and clears TS immediately. `checkEmptyExit` covers all four rates. `checkTruncatedFrame` cuts off a voiced frame inside K3. |
| 4 | §2.2.4, Fig. 2-5 (12, 17) | `checkCommandAfterEmpty` sends `$60` immediately. The next eight bytes leave BL set and the ninth starts speech. |
| 5 | Table 2-2, Fig. 2-7 (13, 20) | `checkRateAliases` compares all 64 encodings. D7, D5 and D3 are ignored. D2 selects a prefix, in which case D1–D0 are also ignored. `checkLegacyRateSnapshot` preserves old saved bits. |
| 6 | §§2.3.3, 3.2.3 (16, 29) | `checkInterruptLatch` checks entry, BL rising, TS falling, status acknowledgement and software reset at the chip. See the discrepancy below. |
| 7 | Table 2-3 (19) | `checkFixedPeriods` counts 200, 150, 100 and 50 samples between frame reads, checking each last sample before the read. |
| 8 | Table 2-4 (19) | `checkVariablePeriods` alternates prefixes 11, 00, 10, 01 within one stream and checks the cursor at each transition. |
| 9 | Table 4-1, Fig. 4-1 (31–32) | `checkFrameWidths` chains voiced, repeat, unvoiced, silence and stop. It checks consumption of 50, 11, 29, 4 and 4 bits, then repeats with two extra bits per frame and checks STOP decoding. |
| 10 | §§2.3.7, 3.4 (20, 29) | `checkResetRouting` verifies that `$70` is data during Speak External and resets in command mode. Hardware clear is a separate operation. |

### Two ways to end a phrase

[B] The [external speech flowchart](https://www.sprow.co.uk/bbc/hardware/speech/tms5220c84.pdf#page=17)
joins the paths at the FIFO purge. The stop path waits for completion.
The empty path halts synthesis. [B] A reading of
[US 4,335,277, Fig. 8f](https://patents.google.com/patent/US4335277A/en)
through the delayed talk latch suggested waiting for the frame boundary
in both cases. We follow the C part's explicit host status rule in §2.2.4.
[F] Pin-level timing and a STOP exactly coincident with BE would require
a logic trace. POM2 gives BE priority as drawn and resolves it within
the sample that reads the last bit. `checkStopAtEmpty` places STOP in
bits 69–72 of a nine-byte stream at all four fixed rates, both live and
after restore. It checks immediate `$60` status and command acceptance.
This records the model choice only.

On `ab5bd8a5`, `$60` followed by `$0F` and 15 zeros left the chip reporting
`$00` with 16 bytes still counted. Nine zero bytes instead gave `$E0`
at sample 3826 and `$60` at 4001. That extra wait of 175 samples is
21.875 ms at nominal 8 kHz. These are emulator observations.
Both exits now give `$60`. In `echoplus_tms5220`, `checkExternalTermination`
reads the port twice per poll, as [C] Street SOUND2 `$5BD5–$5BE7` does.
The card returns `$7F` on the second read, then `$5F` after eight new
bytes and `$9F` after nine.

### Conflicting labels and silicon variants

- [B] The [C manual, Fig. 4-1](https://www.sprow.co.uk/bbc/hardware/speech/tms5220c84.pdf#page=32)
  labels unvoiced frames 31 and 33 bits. Its lines end at K4.
  Table 4-1 and the accompanying text give
  `4 + 1 + 6 + 5 + 5 + 4 + 4 = 29`, or 31 with the prefix.
  The [1981 TMS5220 manual, Fig. 5](https://cdn.hackaday.io/files/21000898464000/tms5220.pdf#page=12)
  also ends at K4. We use the fields. Adding two padding bits would
  shift the next energy code.
- [B] The older §3.3 note 2 conditions the entry interrupt on BE
  previously being low. C §2.3.3 explicitly describes an interrupt
  at entry, even though its §3.2.3 lists only TS falling and BL rising.
  POM2 follows the command description on entry and §3.2.3 thereafter.
  [F] Probe /INT on an already empty C part to settle the ambiguity.
  [A] Aikens' trace leaves this pin unconnected to the Apple II.
- [B] §3.4 specifies /WS and /RS low for 1 ms at power-up. [D] POM2
  follows MAME `a2mockingboard.cpp` at `mame0289` for bus reset.
  [F] A trace of both strobes during a held write and a read would
  settle overlap. [B] §3.1 allows RC, an external clock or a
  mask-selected resonator. [A] The traced board uses R19 and RV3.
  [F] Count ROMCLK to measure the trim (nominal 160 kHz).

Reproduce with assertions enabled in the test build.

```sh
cmake --build build --parallel 3 --target test_tms5220 test_echoplus_tms5220
ctest --test-dir build -R '^(echoplus_tms5220|tms5220)$' --output-on-failure
```

## Sony 800K tachometer

[B] Apple [699-0321, sheet 21](https://www.bitsavers.org/pdf/apple/disk/sony/MP-F51_specs/699-0321_800K_Double-Sided_ERS_Aug85.pdf#page=19)
and [699-0452-A, sheet 20, §3.2.4.11](https://www.bitsavers.org/pdf/apple/disk/sony/MP-F51_specs/669-0452-A_800K_Double-Sided_ERS_Sep86.pdf#page=20)
specify 60 pulses per revolution and a period accuracy of ±0.2% (STD).
Rounding each period down left one irregular interval at the turn boundary.
`Sony35Drive::senseValue` now derives the 120 half-periods from the same
angular position as the GCR data, including after a change of speed zone.

`smartport_35_smoke` moves the head to tracks 0, 16, 32, 48 and 64 and samples
two turns per zone. Each turn must have 60 rising edges. Each gap must be
the floor or ceiling of one sixtieth of a turn in CPU cycles. This is a
deterministic simulation check, independent of the drive's period statistics.
It failed with the old division. The test also covers a negative origin and
reading an older snapshot without a saved angle.

[A] The [M2 log](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/docs/build_log/m2.md)
reports 392.93 Hz and **48.9% duty** at track 0. The stored
[scope image](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/docs/captures/m2/2026-10-10_tach_track0_2ms.png)
shows 392.678 Hz and approximately equal high and low intervals. These
are separate readings. The [counter log](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/docs/captures/m2/2026-10-10_zone_seeks_tach.txt)
gives 196, 214, 236, 262 and 294 edges in half a second on tracks
0, 16, 32, 48 and 64 respectively (294 also at 79). With 60 pulses per
turn those counts correspond to 392, 428, 472, 524 and 588 rpm.

[F] POM2 approximates duty as 50% in all zones. For absolute phase,
compare /TACH with a known sector address on a scope.
[The spin-up and step limits](README.md#sony-800k)
do not establish typical /READY delays.

## Sony sense lines

[A] Eleven A2M2053 files were retrieved with Scrapling at revision
`9eb1d0f7`. In the [probe's register order](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/firmware/src/mech_addr.h)
the status bit for selector `n` is `1 << n`. The probe puts SEL at bit 0
and CA0–CA2 at bits 1–3. POM2 puts SEL at bit 3. The test drives those
pins directly with LSTRB low, so a wiring error is visible.

| Published M1 sample | Probe word | /TK0 | /CSTIN | /WRTPRT | Stopped /TACH |
|---|---|---|---|---|---|
| [Empty](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/docs/captures/m1/2026-10-10_status_no-disk.txt) | `$B016` | 0 | 1 | 0 | 0 |
| [Writable](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/docs/captures/m1/2026-10-10_status_disk_write-enabled.txt) | `$B03C` | 1 | 0 | 1 | 0 |
| [Protected](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/docs/captures/m1/2026-10-10_status_disk_protected.txt) | `$B0B4` | 1 | 0 | 0 | 1 |

`testSony35CapturedSenseLines` compares all 15 stable bits on all three
rows. It masks only probe bit 7, the stopped tachometer. POM2 holds it
low. Both loaded rows were captured away from track zero, so the test
steps once to reproduce /TK0 high. [F] The captures do not establish
whether insertion alone moved the head.

[A] [M1 step 3](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/docs/build_log/m1.md)
reports 27 ns for CA0 rising to RD falling between SIDES and DRVIN.
On the opposite edge the [scope](https://github.com/robertrico/a2m2053_controller/blob/9eb1d0f7f3fa81f7418cafdcce978ecabcb5c81c/docs/captures/m1/2026-10-10_settle_ca0-fall_rd-rise_50ns_measured.png)
shows 35.16 ns. These are electrical delays on one unit, well below a
1 MHz CPU cycle. They give no mechanical settling interval.

## CS8900A interface selection

[B] Cirrus [DS271F2, Table 12 and §3.10.4.3](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=36)
gives AUIonly priority. Automatic selection falls back to AUI in the
absence of valid 10BASE-T activity and monitors 10BASE-T for its return.
[LineCTL and LineST, pp. 62–63](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=62)
give separate fields for interface selection and link integrity.

| Case in `uthernet_cs8900_smoke` | `LineST` at `$0134` |
|---|---|
| Reset without a partner | `$0014` |
| Automatic, no partner, or AUI forced | `$0114` |
| Automatic with an active 10BASE-T partner, normal polarity | `$1294` |
| Forced 10BASE-T without a partner, RX or TX enabled | `$0214` |

These are emulator results. Previously auto mode with no partner returned
`$0014`. The test unplugs the backend between byte reads and checks that
the old high byte completes the word. The next word reports AUI.

[F] The reset value leaves both interface bits clear. POM2 sets 10BT in
forced mode with no link while either half is enabled. On an unplugged
card read `$0134` at reset, after writing `$0053`, `$0093` and `$00D3` to
LineCTL and after disabling both halves. POM2 treats the backend as an
active partner immediately. Link acquisition and loss delays remain open.

## IIc serial clocks

[B] [Apple 050-0093-A, sheet 4 of 5](https://downloads.reactivemicro.com/Apple%20II%20Items/Hardware/IIc/Technical/Apple-IIc-Schematic-Page-4.jpg)
shows the 74LS161 divider at UC7. Pin 12 gives 14M divided by eight.
The 1.8432 MHz crystal on the drawing is optional. The parts fitted to
real boards settle which configurations existed.

| Board marking | [A] Visible on the photographed specimen |
|---|---|
| 820-0115-B | The [unmodified board](https://cowgod.org/apple2/iicserial-orig.jpg) has a DIP at the 74LS161 legend. |
| 820-0115-C | [Cowgod’s second board](https://cowgod.org/apple2/iicserial-fixed.jpg) has a metal can at that position. The [Old Crap close-up](https://oldcrap.org/wp-content/uploads/2019/05/dsc_0060.jpeg) shows FOX 8452, 1.843200 MHz. The [Commons board](https://commons.wikimedia.org/wiki/File:Apple-IIc-Motherboard-Flat-Top.jpg) has a Saronix 1.8432 MHz oscillator marked 84 and 46, and monitor ROM 342-0033-A. |
| 820-0180-A | The [1986 board](https://oldcrap.org/wp-content/uploads/2019/05/dsc_0007-3.jpeg) has a Saronix 1.8432 MHz oscillator marked 86 and 38. |

The two Cowgod photographs show **different PCB revisions**. Neither
the copyright year nor the 74LS161 legend establishes which clock is
present. [A] An [NTSC board owner](https://www.applefritter.com/content/need-help-iic-1843200-crystal)
reports an oscillator on a 74LS161 footprint. [Divarin](https://www.applefritter.com/content/early-apple-iic-serial-port-timing-issues)
reports a board without the crystal and [replacing ROM 255 with ROM 0](https://www.applefritter.com/content/early-apple-iic-serial-port-timing-issues#comment-95653).
[C] In the local ROMs, the revision byte at `$FBBF` (offset `$3BBF`)
is `$FF` in `apple2c-16K.rom` and `$00` in `3420033a.256`.
It identifies firmware. Choosing the serial clock by that byte would
change the hardware when the user replaces a ROM.

At nominal NTSC 14,318,180 Hz the divider gives 1,789,772.5 Hz.
With the same 6551 divisor (6 × 16), the calculated rates are 18,643.46
and 19,200 baud, respectively. POM2 keeps the 1.8432 MHz clock for the
IIc profiles. [F] The divider variant is unmodelled. Check both ACIA
clock inputs and TxD bit widths with a known control byte on a dated
board before attributing a transfer failure to this difference.
The photographs establish component markings only.

## Serial status and keyboard

[B] Rockwell R6551 (1987 databook p. 2-114, cited in the driver) and
[WDC W65C51N, p. 10](https://www.westerndesigncenter.com/wdc/documentation/w65c51n.pdf#page=10)
agree on the two status bits once an input change interrupts. The first
edge captures **both** DCD and DSR. Reading STATUS acknowledges that sample.
A different pair now present produces a second interrupt. A round trip to
the captured levels produces none. CTS continues to control TDRE live.
The existing IRD and DTR rules for each machine stay in force.

`ssc_acia_smoke` used to lose the first pair when the cable changed twice.
It now checks independent inputs, a short connection, a return to the
sampled levels and rewind. `session_cards_net` saves before the guest reads
the connection IRQ. It sees the connection, then the session's simulated
hang-up, then idle. See the [SSC1 format](../../session-format.md#the-cable-is-unplugged-kinds-42-44-serial-kind-7).

[B] Apple IIc Technical Reference Manual [Figs. 11-16 and 11-17, pp. 254–255](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/machines/Apple%20IIc%20Technical%20Reference%20Manual.pdf#page=282)
route the keyboard encoder strobe to the IOU and serial port 2. The IOU
latches the key separately and generates repeat internally.
[Appendix E, pp. 339–340](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/machines/Apple%20IIc%20Technical%20Reference%20Manual.pdf#page=367)
confirms the trailing interrupt and excludes repeat from keyboard interrupts.
The tests acknowledge the IOU and ACIA in both orders and introduce a key
while a carrier change is pending. [F] Measure the DSR pulse width on pin 17
and poll `$C0A9` with DTR off. Neither figure provides that timing.

## Liron unit numbers

[B] [SmartPort Technical Note #2, September 1989 collection p. 515](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Companies/Apple/Documentation/Apple%20II%20Technical%20Notes%201989-09.pdf#page=515)
defines INIT `$05` with unit zero as a reset of the whole chain. Apple
warns against issuing it from applications. The IIc manual distinguishes
[warm start with a valid vector, p. 123](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/machines/Apple%20IIc%20Technical%20Reference%20Manual.pdf#page=151)
from boot. Its [DB-19, Fig. 11-26, p. 274](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/machines/Apple%20IIc%20Technical%20Reference%20Manual.pdf#page=302)
has no RESET pin. See [the Liron board and firmware evidence](../../../src/LironCard.cpp)
for the separate phase sequence that resets its bus.

[C] `smartport_liron_parity` executes the Liron ROM at `$C50D` with two
distinguishable test images. After scanning bay 5, it adds bay 0. With
the firmware's saved count intact the warm-reset path still reports one
unit and reads `02 02 02 02` from block 2 of unit 1. Explicit INIT reports
two units on the next STATUS. Block 2 then starts with `33 33 33 33` on
unit 1 and `02 02 02 02` on unit 2. A separate run checks power cycling.

The emulator keeps the number until a bus reset or a new scan. [F] A
physical //e, Liron and two UniDisks are still needed to verify what the
drives retain. Trace PH0 and PH2 through Ctrl-Reset and check disk identities
without booting or initiating another scan.

## CS8900A receive status

[B] Cirrus [DS271F2 §4.4.7, p. 55](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=55)
defines two separate bits. Hashed is bit 9. On a good hashed frame the
six high bits give the index into the logical address filter (LAF).
IAHash, bit 6, also needs IAHashA. The chip queues received frames
([p. 85](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=85)).
POM2 now keeps that enable with the frame. Changing the filter before
reading the queue used to change the reported result retroactively.

`testHashFilteredRxEventFormat` queues `04:00:5e:00:00:01`, hash index 34,
then stops the receiver to change RxCTL. Both RxEvent (`$0124`) and
RxStatus (`$0400`) must read `$8B44` after `$0145 → $0185` and `$8B04`
after the reverse change. `session_cards_net` repeats the transition across
a save and restore. See the [queue flag](../../session-format.md) for compatibility.

**Own address with a matching LAF bit.** [§5.2.12.1, p. 88](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=88)
assigns the hash format on a hit. [Table 26, p. 89](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=89)
shows the individual hash hit with bit 6 set but does not split out
IAHashA disabled. POM2 follows the explicit bit definition on p. 55.
An own-address packet admitted through IndividualA still reports the
index on a hit, with bit 6 clear if IAHashA was clear.
`testOwnAddressThroughTheHashFilter` checks the hit and miss cases.
[F] Verify this interpretation and the sampling instant on silicon.
Fill the LAF, receive a frame to the card's MAC under `$0505` and `$0545`,
then repeat with SerRxON cleared during a change between arrival and read.
Compare RxEvent and RxStatus for each frame.

## Z8530 ten checks against the 1986 manual

The [Zilog technical manual](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf)
in the December collection matches the SHA-256 entry for `z8530.pdf`.
The table cites PDF pages. [B] refers to the documented register or
protocol rule. Each row has a separate test in
[the SCC test suite](../../../tests/scc8530_manual.inl). The first five
checks failed on the previous implementation. The last five passed before
and after the changes.

| Pass | Question and primary evidence [B] | Result in POM2 |
|---|---|---|
| 1 | Does WR5 encode short synchronous words? [Table 5-1](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=51), [byte sync](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=57), [SDLC](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=62) | Corrected. All four synchronous selections now shift one to five bits at the requested length. At 9,600 bit/s and 3.6864 MHz, each bit takes 384 clocks. |
| 2 | Where does local loopback put parity? [§5.1](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=50), [WR14](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=92) | Corrected. All 448 combinations of 5–7 data bits and odd or even parity return the generated bit to RR8. The transmit callback receives the payload. |
| 3 | Can RR1 report bad parity before the read? [§7.2.2](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=96) | Corrected. In 7E1, `$81` is valid and `$01` is faulty. The error belongs to the FIFO entry, survives a snapshot and stays latched after the read until Error Reset. |
| 4 | What does RR0 D4 show when WR11 selects the crystal? [p. 5-2](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=51) | Corrected. Async reads zero even after a previous active /SYNC input. SDLC still exposes Hunt. |
| 5 | Is RR2B modified when VIS is clear? [Table 7-4](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=86), [§7.2.3](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=96) | Corrected inspection. With base `$81` and no pending source, the low and high layouts give `$87` and `$E1`. Inspection now agrees with the control port before the first read and after service. |
| 6 | Which channel reports pending interrupts? [§7.2.4](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=96) | Confirmed. With both receivers pending and MIE clear, RR3A gives `$24`, RR3B zero. Reading A then B leaves `$04` then zero in RR3A. |
| 7 | Which WR15 bits read back? [§7.2.9](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=97), [Fig. 7-25](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=98) | Confirmed. All 256 writes read back with mask `$FA` on this NMOS model. |
| 8 | How does the baud generator scale its constant? [Tables 6-1 and 6-2](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=67), [§§7.2.7–8](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=97) | Confirmed. Both clock sources reproduce all nine rates from 38,400 to 150 bit/s at 2.4576 MHz ×16. RR12 and RR13 return the programmed bytes. |
| 9 | Does direct data I/O consume a register selection? [p. 3-6](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=31) | Confirmed. The channels share a pointer. A direct read and a direct write preserve it until the next control access, which consumes it. |
| 10 | Does the residue code vary in asynchronous mode? [§7.2.2](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=96) | Confirmed. RR1 D3–D1 stay `011` before and after the data read for all 192 asynchronous WR4 encodings. |

### Z8530 asynchronous reception

[B] [§§5.1.1–2 and Table 5-1](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=50)
give independent word lengths and one stop sample at the receiver.
[WR1](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=79)
specifies the pending and held conditions. The following ten checks
run in `scc8530_smoke`.

| Case | Expected result |
|---|---|
| 1. WR5 shorter than WR3 | An isolated word continues with stop and idle ones. A one-bit zero with even parity reads `$FC` at eight bits. |
| 2. WR5 longer than WR3 | The receiver can sample a data bit as parity or stop. `checkIndependentWidths` covers 8 × 4 lengths, three parity modes and five patterns, live and restored. |
| 3. WR5 changes during transmission | `checkWidthRestore` changes both channels after the first bit and restores both original widths. |
| 4. Eight bits with even parity | For payload `$01`, `receiveAsyncFrame` accepts `$301` and flags `$201`. `receiveByte` makes no claim about unavailable samples. |
| 5. Stop length | `checkSampledFrames` tests one, one and a half and two stops at ×16. Only the first sample counts. |
| 6. Simultaneous errors | `$001` sets RR1 D6 and D4. Only parity stays latched after the character leaves the FIFO. |
| 7. Interrupt modes | With parity special, all four WR1 modes distinguish interrupt requests from FIFO locking. |
| 8. Error behind good data | The special-only interrupt appears once the character is read (corrected 2026-12-30: Zilog 1986 p. 4-5), and clears on Error Reset with another good byte waiting. |
| 9. Disabled transmitter | `checkDisabledEom` tests WR1, WR9 and WR15 masks on both channels. The EOM latch stays set while the interrupt copy shows D6 clear. |
| 10. Pending status | A pending CTS report survives `$C0`. Combined `$D0` releases it and presents the disabled-transmitter report. |

[B] [WR0, p. 7-2](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=77)
explicitly describes the disabled-transmitter command. The ordinary
falling edge of the enabled transmitter's latch generates no interrupt.
[F] The number of status resets needed for the disabled case remains
unmeasured. The test checks the live latch after two resets.

[F] Loopback assumes stable WR4, isolated words and a common bit rate.
It does not sample the next start bit when lengths differ. The SDLC
transport still exchanges whole bytes. The short-word test checks when the
shifter finishes, without asserting bit packing across a frame.
[B] [§6.1](https://www.ardent-tool.com/datasheets/Zilog_Z8030_8530_Tech_Manual_Sep1986.pdf#page=66)
requires a final clock selection before enabling the circuits. A live
switch can produce arbitrarily narrow pulses. [F] Their effect on the
current character is unknown. `checkClockAfterSwitch` covers the next
word only. A pending BRG divider write used to override WR11 even after
the previous word finished. The next 8N1 word now takes 3,840 clocks at
9,600 bit/s on /RTxC. Selecting the BRG again while idle gives 38,400.

## CS8900A loopback check sequence

[B] Cirrus [DS271F2 §4.4.22](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=67)
connects the encoder to the decoder. [Table 36 and note 8](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=106)
leave padding independent of automatic CRC generation.
[RxCFG, RxEvent and RxCTL](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=54)
specify CRC buffering, error status, admission and the eight-byte minimum.

`testLoopbackFcs` failed with an invalid check sequence accepted as
good. It uses the 60-byte reference frame from `testReceiveBufferCrc`
and changes the last check byte from `$7B` to `$7A`.

| Test in `uthernet_cs8900_smoke` | Observed after correction |
|---|---|
| Good FCS, individual address | RxEvent and RxStatus `$0504`. |
| Bad FCS, CRCerrorA clear | No frame queued, TxEvent `$0108`. |
| Bad FCS, CRCerrorA set | `$1004`. BufferCRC selects 64 or 60 bytes. The last byte with BufferCRC remains `$7A`. |
| 20 supplied bytes, InhibitCRC | With padding, 60 wire bytes and 56 before FCS. Without padding, 20 and 16. The test frames have both errors (`$3004`). |
| No padding, InhibitCRC | Seven bytes always drop. Eight can pass with promiscuous reception and both error enables. |

`session_cards_net` checks the received octets after changing RxCFG
and restoring a queued frame. [C8S flag 7](../../session-format.md)
marks the explicit FCS. [F] The combined error gates are inferred from
the two discard rules. The external host interface still omits valid
FCS bytes and cannot preserve malformed wire traffic in general.

## CS8900A collisions and counter reports

[B] Cirrus [DS271F2 §3.9.5.5](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=34)
and [Table 37, p. 107](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=107)
allow a collision test inside the chip. Select 10BASE-T and write `$0219`
to TestCTL. With TxCMD `$02C9`, Onecoll stops after one collision. With
`$00C9`, the chip stops on the sixteenth. [TxCFG and TxEvent, pp. 57–58](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=57)
place the count at bits B–E and 16coll at F. The old model returned
`$8008` in both cases and left the total at zero. The test now reads
`$0808` then `$8008`. AnycolliE covers either result.

[B] [BufCFG and the counters, pp. 60–62](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=60)
specify a ten-bit count, a warning on the transition from 511 to 512
and a clear on read. [ISQ priority, p. 78](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=78)
puts RxMISS and TxCOL after the event registers, with one outstanding
report per counter. `testCounterReports` crosses the TxCOL threshold
inside a retry sequence, then fills the receive queue in full duplex.
After RxEvent and BufEvent, reads give `$8010` (512 misses), `$83D2`
(527 collisions), then zero. A direct counter read consumes its report
too. The lifetime drop count in the UI is independent of the register.

[F] The table asks for an internal counter check without naming TxCOL.
POM2 counts each internal collision there and returns the live count on
service. Verify both on silicon by reading `$0132` after each test and
delaying service across a wrap. The ISQ tests exercise the chip model.
They establish no physical slot interrupt or reliable 8-bit interrupt mode.

## CFFA drive geometry

[B] [ATA-2 revision 4c §§6.2.7 and 7.2](https://arxv.wirehaze.ovh/ATA-2_X3T10_0948D_R4C.PDF#page=33)
defines Device/Head bit 6 and the [CHS calculation](https://arxv.wirehaze.ovh/ATA-2_X3T10_0948D_R4C.PDF#page=38).
POM2 supports 1–16 heads and 1–255 sectors per track. A zero count
specifies 256 sectors for a transfer (§6.2.10). There is no sector
256 in CHS. Until this change, `$91` with zero kept the old track
length while changing the head count.

[B] [§7.18, PDF p. 61](https://arxv.wirehaze.ovh/ATA-2_X3T10_0948D_R4C.PDF#page=61)
requires ABRT on unsupported geometry, then IDNF on media accesses
until a valid translation is established. `ata_block_device` checks
both address modes, a new `$91`, reset, and snapshot recovery.
`session_cards` repeats the rejected command through slot 7 on a ][+
and reads the error after restoring the machine.

POM2 clears IDENTIFY word 53 bit 0 while the translation is invalid,
keeps the previous pair for diagnostics and restores a valid geometry
on reset. Those are model choices. Words 57–58 still report the full
image capacity for CFFA firmware compatibility, including a partial
last cylinder. This differs from §7.15.25.

## W5100 receive capacity

[B] [W5100 v1.2.8 p. 36](https://docs.wiznet.io/img/products/w5100/W5100_DS_V128E.pdf#page=37)
defines the received size from two pointers and gives a 2,048-byte
example. [C] [WIZnet ioLibrary for W5100](https://github.com/Wiznet/ioLibrary_Driver/blob/86f8d55b885b82482833134e3a667b17d99b17e2/Ethernet/W5100/w5100.h#L543-L573)
specifies OPEN initialization, the RX allocation as the upper bound
and wrap at 16 bits. [F] Neither settles the conflicting initial
values of Sn_RX_RD. POM2 uses zero. The internal write pointer stays
private. The register map reserves `$042A`, which the DNS extension uses.

`testFullReceiveRing` in `w5100_socket_seam` failed on the first
exact fill. POM2 reserved a byte and stopped polling with 32 bytes
of payload room left. The checks now cover all four allocations
from 1 to 8 KiB in TCP and UDP, including these boundaries.

- A whole turn can be pending with equal physical offsets. RECV with
  an unchanged read pointer keeps all bytes. Advancing by one turn
  empties the ring only on RECV, including across `$FFFF`.
- A partial read frees exactly that many bytes. One TCP byte or a
  zero-length UDP datagram with its eight-byte header can fit. An
  oversized datagram leaves the ring untouched.
- [Session version 3](../../session-format.md) preserves the difference
  before and after the pointer write. Reopening starts with no data.

These are tests against a fake socket. A card capture would establish
the maximum usable payload for a given allocation and protocol.

## W5100 PTIMER and PMAGIC

[B] WIZnet [W5100 v1.2.8 p. 25](https://docs.wiznet.io/img/products/w5100/W5100_DS_V128E.pdf#page=26)
defines two writable bytes, PTIMER at `$0028` (reset `$28`) and PMAGIC
at `$0029` (reset `$00`). The example programs 200 for about five seconds.
POM2 models register access only. It does not negotiate PPPoE.

The virtual DNS extension uses a read-only zero at PTIMER to announce
itself. A rewind used to write the reset value over the guest's timer
even with the extension off throughout. The saved DNS flag distinguishes
a marker from a guest write of zero. It never changes the current host
preference. `uthernet2_w5100_smoke` checks 200 and zero, both directions
of a preference change, the reset bytes and the replay comparison.

`session_cards_net` reloads 200 and zero before applying the host
preference. The marker masks the byte until the user disables the
extension. Only a guest-written zero needs [W5S version 2](../../session-format.md).
In version 1 a stored zero is ambiguous. POM2 interprets it as the
legacy marker and restores `$28` on a stock card.

## Epson consecutive dots

[B] The [FX-80 manual, p. 144, Fig. 13-1](https://www.bitsavers.org/pdf/epson/printer/P8294014-0_FX80_Users_Manual_1983.pdf#page=175)
shows five consecutive requests for the same pin printing dots 1, 3 and 5.
[Table 13-1, p. 148](https://www.bitsavers.org/pdf/epson/printer/P8294014-0_FX80_Users_Manual_1983.pdf#page=179)
and the [ESC/P reference, pp. R-67–68](https://files.support.epson.com/pdf/general/escp2ref.pdf#page=298)
identify the restricted nine-pin modes as 2 (`ESC Y`, 120 dpi) and
3 (`ESC Z`, 240 dpi). Mode 1 (`ESC L`) also uses 120 dpi and allows adjacent
dots. POM2 follows the effective mode after `ESC ?` reassignment.

For each column, suppress only the pins that actually fired in the
preceding column. `testEpsonConsecutiveDots` sends `81 C1 C1 FF FF`
one byte at a time to the FX and RX models. Modes 2 and 3 print
`81 40 81 7E 81`. The head advances five columns and the sound receives
2, 1, 2, 6, 2 strikes. Modes 0 and 1 retain the input. [F] POM2 starts
each command with every pin available. Check recovery across two contiguous
commands on paper by splitting a run after the first fired column.

## FX-80 nine-pin graphics

[B] The [1983 FX-80 manual, pp. 149–150](https://www.bitsavers.org/pdf/epson/printer/P8294014-0_FX80_Users_Manual_1983.pdf#page=180)
and [FX Series volume 1, pp. 152–154](https://files.support.epson.com/pdf/fx80__/fx80__uv.pdf#page=169)
assign wire nine to D7 of the second byte. The
[printed program, Fig. 11-6](https://files.support.epson.com/pdf/fx80__/fx80__uv.pdf#page=171)
uses 128 to fire it. [ESC/P C-191](https://files.support.epson.com/pdf/general/escp2ref.pdf#page=198)
instead names D0. For the FX-80 the model manuals agree with each
other and the sample output. POM2 follows D7. [Volume 2, App. B](https://files.support.epson.com/pdf/fx80__/fx80__u1.pdf#page=45)
names the FX and RX-100. The [command matrix](https://files.support.epson.com/pdf/general/escp2ref.pdf#page=371)
also leaves the 1983 RX-80 entry empty.

On `0710f6fe`, `ESC ^` consumed the whole image without entering
graphics mode. `imagewriter_escape` now exercises these ten cases.

| Pass | Observable result |
|---|---|
| 1. Single density | 60 columns advance one inch. |
| 2. Double density | The same count advances half an inch. |
| 3. Count | `00 01` takes 256 pairs. The head waits for each second byte. |
| 4. Ninth wire | With eight upper pins set, all 256 second-byte values produce eight strikes for 0–127 and nine for 128–255. |
| 5. Vertical position | Fig. 11-6 matches separate eight-wire passes offset by 24/216 inch, pixel for pixel with both round and square dots. |
| 6. Adjacent columns | The 256-column run fires every upper pin consecutively, including at 120 dpi. |
| 7. Spacing | `ESC 0` after a zero-width run sets the next feed to 9/72 inch. |
| 8. Travel | In draft simulation a 240-column run takes the same time as `ESC *` mode 0 or 1 within 20 ms. |
| 9. Margin | Reassigning K leaves `^` independent. A two-column pica margin permits twelve 60 dpi columns. Extra control bytes stay data. A rounding error previously printed column thirteen. |
| 10. Recovery | Hard reset abandons half a pair. The RX-80 and both MX models skip the body and resume at the next text byte. |

[F] Skipping an unsupported body is a parser choice. The timing check
compares simulated passes. No mechanical duration was measured.

## ThunderClock Plus firmware

[B] Thunderware [ThunderClock Plus](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/clocks/ThunderClock%20Plus.pdf#page=27),
chapters IV–V, and [ProDOS User’s Guide, RATE](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/clocks/ThunderClock%20-%20ProDOS%20User%27s%20Guide.pdf#page=10).
[C] We ran the local 2 KB Thunderware U9 v1.3 EPROM
(SHA-256 `ecca793179427fdd193373080bf23e49a95743bd7b5e0b218c747663938b6c03`)
in slot 4 with the Apple II Plus Monitor. The test calls `$Cn0B` with A
holding a character and `$Cn08` to read the result in `$0200`. The fixed
time of Saturday 9 May 2026 at 14:37:42 distinguishes the 12-hour
and 24-hour formats. No host clock changes are involved.

| Pass | Evidence | Result in `testFirmwareInterface` |
| --- | --- | --- |
| 1 | [B] IV pp. 4-1–2 | `#` returns six two-digit fields, including weekday 06 and day 09. |
| 2 | [B] IV p. 4-1, [C] U9 | X is the character count before CR. The fallback used to restore incoming X (`$57` in this test). It now returns 17. |
| 3 | [C] U9 | The manual transcription gives `$80` for CR. The EPROM writes `$8D` after the digits and returns that byte in A. The caller's Y survives. |
| 4 | [B] V p. 5-4, [C] U9 | Comma selects 64 Hz after 2,048 Hz. |
| 5 | [B] V p. 5-4, [C] U9 | Period selects 256 Hz after 64 Hz. |
| 6 | [B] V p. 5-4 and ProDOS guide PDF p. 10 | Slash selects 2,048 Hz. TUT restricts its own RATE command to 64 and 256 Hz due to overhead. |
| 7 | [C] U9 | Both seven-bit and high-bit ASCII select the same rates. Write returns the caller's A, X and Y. |
| 8 | [B] V pp. 5-2–3, [C] U9 | Rate writes disable requests. Selecting `#` preserves enable. Reading the time disables requests and preserves the selected frequency. |
| 9 | [B] IV p. 4-1, [C] U9 | The EPROM prefixes `%` and `&` with a quote and `<` and `>` with a space. Verify 12/24 hour formats and lengths. |
| 10 | [B] IV p. 4-2 and V p. 5-4, [C] U9 | The EPROM's `!` time-setting sequence returns TP to 64 Hz. This is firmware behaviour. The bare chip's TIME_SET command leaves a normal TP setting alone. |

The old fallback ignored every write. It now generates a low-high-low
strobe for the three rate selectors. Checks 1–8 run against the fallback
in slots 1, 4 and 7. The EPROM path requires the full dump and Monitor.
The fallback still implements numeric reads only. POM2 assumes SET on
the physical write-protect switches. [F] The timing pulse phase at a
rate change would need a pin trace.

```sh
cmake --build build --target test_clock_card test_clock_card_dos_driver
ctest --test-dir build -R '^clock_card_(smoke|dos_driver)$' --output-on-failure
```

## TMS9918A ports and sprites

[B] TI [TMS9918A, TMS9928A and TMS9929A Video Display Processors Data Manual](https://www.bitsavers.org/components/ti/TMS9900/TMS9918A_TMS9928A_TMS9929A_Video_Display_Processors_Data_Manual_Nov82.pdf),
November 1982. The tests in `ezcolor_card` use the TMS9918A.
Printed page 2-11 corresponds to PDF page 20.

| Pass | Evidence [B] | Decision and regression |
| --- | --- | --- |
| 1 | §2.1.2 | A status read after a single control byte allows a fresh register pair. Verify R7 receives `$4F`. |
| 2 | §2.1.3, Table 2-1 | The write address increments through the carry from `$12FF` to `$1300`. |
| 3 | §2.1.5 | Read setup fetches the first byte. Three spaced reads return the three written bytes without a dummy read. |
| 4 | §§2.1.6, 2.3.1 | F can be pending with IE off. Enabling IE asserts /INT immediately. Disabling IE preserves F. Reading status clears F and /INT. |
| 5 | §§2.1.7, 2.3 | Pin reset clears R0, R1, the status flags and the interrupt. |
| 6 | pp. 2-26–28, Fig. 2-21 | A 16 × 16 sprite uses 32 bytes. Check all four quadrants through both rendering paths. |
| 7 | pp. 2-26–27 | Early Clock in byte four moves X from 72 to 40. Magnification turns each set bit into a 2 × 2 block. |
| 8 | §2.3.2 and p. 2-27 | A Y byte of 208 ends the list. Replacing it with 39 exposes a transparent sprite whose last bit alone overlaps. Removing the overlap clears coincidence on the next scan after acknowledgement. |
| 9 | §2.3.3 | Indices 0, 2, 3, 4 and 5 on one line produce `$45`. The index is 5, and fifth-sprite status alone does not raise /INT. A pending F suppresses a new fifth-sprite flag. |
| 10 | §2.3.3, pp. 2-26–27 | After acknowledging F, scanning the next picture must report the same fifth sprite however the host divides the time advance. |

`testTiPorts` covers 1–5 with and without VRAM access windows.
`testTiSpriteFields` covers 6–8. The size paragraph on p. 2-27 says
31 bytes and then 32. Figure 2-21 lists offsets `$00` through `$1F`,
A above B on the left and C above D on the right. The tests isolate
bit zero of byte `$1F` in both the picture and the collision detector.

`testTiFifthSprite` covers 9–10. On `8d694e99` a call crossing the end
of the picture reset scan progress and returned before processing the
elapsed lines in the new picture. Splitting at rollover returned `$45`.
POM2 now finishes the current frame and processes the remainder before
returning. Without intervening writes a whole additional frame settles
the raster and sticky flags. The test also compares seven frames plus
a quarter with separate calls.

[F] The status-read guarantee says nothing about a data-port transfer
between control bytes. POM2 follows [D] openMSX `VDP.cc` at `a0a4f24199`
for that case. A hardware test would interpose a data read or write and
check whether the second control byte still selects a register.
The [border-only collision question](../sources-research-2026-12-10/video_report.md)
also remains open. The transparent overlap above is wholly on screen.
The [slot 3 comparison](#ez-color-card-comparison) exercises both questions.

```sh
cmake --build build --target test_ezcolor_card
ctest --test-dir build -R '^ezcolor_card$' --output-on-failure
```

### EZ Color card comparison

[F] [The NMOS 6502 probe](ezcolor-probe.s) uses only the two card
ports. The result below is POM2's prediction in both timing modes.
It is not a measurement of TI silicon.

```sh
R=docs/audits/sources-research-2026-12-28
work=$(mktemp -d)
ca65 "$R/ezcolor-probe.s" -o "$work/probe.o"
ld65 -t none -S 0x2000 -o "$work/probe.bin" "$work/probe.o"
cmake --build build --target test_ezcolor_card
build/tests/test_ezcolor_card "$work/probe.bin"
```

For a comparison use an E-Z Color in slot 3 at 1 MHz with its VDP
interrupt disabled. Use a fresh machine state. The program overwrites
RAM `$0300–030C`, scratch VRAM and display registers and leaves the
card blanked. Load the raw bytes at `$2000`, call `2000G` from the
Apple II monitor and examine `300.30C`. Record the chip marking and
all thirteen bytes. The last byte must be `5A` for a complete run.

```text
0300  00 20 00 00   00 A5 A5 A5   A5 00 00 00   5A
```

- `$0300–0303` isolate the collision bit after two or more frames.
  First, two single dots one pixel apart, then two at the same visible
  position. Expect `00 20`. The next pairs overlap only at x = −1
  (early clock) and x = 256. A `20` indicates a border collision.
- `$0304–0307` and `$0308–030B` are two VRAM sentinels, respectively
  `$2040` and `$0060`. Each column inserts one operation between
  control bytes. In order, no transfer, status read, data read, data
  write. A reset of the byte pair makes `40 60` a fresh write address,
  so `A5` appears only in the first sentinel. A retained pair makes
  `40` finish the previous command and `60` replace the low address,
  predicting `A5` only in the second. A different signature merits an
  address trace. The two controls must work before comparing data ports.

## MC6840 timer registers

[B] Motorola [MC6840 DS9802R3](https://www.limpulsion.fr/upload/docs/6840.PDF).
This scan puts printed page 13 (Table 8) at PDF page 11. The checks
exercise the register interface directly inside `passport_midi`. W means
writing the low byte to complete a timer latch write. The latch stores
the next preset. The counter is the live value a program can read.

| Pass | Evidence [B] | Decision and check |
| --- | --- | --- |
| 1 | Table 1, p. 7 and latch description p. 8 | All three high-byte addresses write the same buffer. The low-byte address selects which latch receives the pair. |
| 2 | Table 1 | Reading a counter's high byte captures its low byte. Reading any of the three low-byte ports still returns that sample five ticks later. |
| 3 | Reset, pp. 6–7 | CR10 presets all counters and preserves programmed latches and CR2. External reset restores `$FFFF`. |
| 4 | Status register, p. 8 | With three pending flags, enabling one timer's interrupt changes `$07` to `$87` immediately. |
| 5 | Status register, p. 8 | A low-byte buffer read leaves flags intact. After status, reading T2 then T1 high bytes gives `$85` then `$04` with T3 masked. |
| 6 | RS-RT sequence, p. 8 | A timeout between status and a counter read must survive the old acknowledgement. The regression includes a previously pending T3 flag. |
| 7 | Individual flag clear, p. 8 | Staging the high byte leaves `$87`. Completing W for T2 clears its own flag only, leaving `$85`. |
| 8 | Tables 3 and 5, pp. 8, 10 | In continuous and single-shot synthesis, W loads the counter when CRX4 is clear and defers the load when it is set. |
| 9 | Wave measurement, p. 12 and Table 8 | Frequency and pulse-width comparisons require a qualifying gate fall or reset to initialise. W clears the counter enable. |
| 10 | Table 2 and prescaler note, p. 7 | Configure CR3 before the T3 latch. All eight prescaler phases survive save and restore with the correct number of clocks remaining. |

Passes 1–3 run in `testPtmTransfers`, 4–7 in `testPtmInterruptSequence`,
8–9 in `testPtmModeWrites` and 10 in `testPtmPrescaleContinuation`.

Two failures reproduced on `220f8aa5`. The [measurement table](https://www.limpulsion.fr/upload/docs/6840.PDF#page=11)
puts W in the enable reset column. The old code used CRX4 alone to decide
whether to reload. In frequency mode that changed the counter from `$0105`
to `$0207` on W. The new latch reads internally as `$0207` while the
counter stays at `$0105` until reset in the fixed-gate model. The test
covers 96 combinations of timer, mode, width and output enable.

The second failure was arithmetic. Adding a nonzero phase to a skip
of `UINT64_MAX` clocks wrapped before division by eight and lost timeouts.
Combining the remainders now gives the same register values, interrupt
and next deadline as splitting the advance eight clocks before the end.
This extreme value tests the emulator API.

[F] The timer 3 gate wiring on the Passport board still needs a continuity
check. No physical gate waveform or external clock latency was measured.

```sh
cmake --build build --target test_passport_midi
ctest --test-dir build -R '^passport_midi$' --output-on-failure
```

## Passport MIDI control words

[B] The example on [Passport MH-02 p. 22](https://www.apple2.robcraig.com/resources/passportmidi.pdf#page=22)
calls `$15` a shutdown. [Tables 5–7, pp. 31–32](https://www.apple2.robcraig.com/resources/passportmidi.pdf#page=31)
and [Motorola MC6850 p. 8](https://www.theoddys.com/acorn/semiconductor_datasheets/MC6850.pdf#page=8)
give the register definition. `$13` selects master reset, `$11` selects
÷16 with 8N2, and `$15` selects ÷16 with 8N1. Both running settings
disable interrupts. `testCardOnABus` verifies 352 and 320 ticks at POM2's
assumed clock and reception with IRQ inactive.

[B] [Pages 20 and 24](https://www.apple2.robcraig.com/resources/passportmidi.pdf#page=20)
reserve timer 3 for software while decoding offsets +6 and +7.
The test writes `$12` at +2 and `$34` at +7 to load `$1234` through the
shared high byte (p. 28). Drum Sync SET/CLEAR at +E/+F leave the timer
and ACIA alone. [Pages 26–28](https://www.apple2.robcraig.com/resources/passportmidi.pdf#page=26)
describe unused timer output mode. The drum clock and start/stop pulse
are described separately on [p. 10](https://www.apple2.robcraig.com/resources/passportmidi.pdf#page=11).
[F] Trace O1–O3 and the sync connector on a board before modelling output
or reset levels. Page 34 says MIDI does not use CTS or DCD. Measure pins
23 and 24 to establish the physical levels.

## Motorola serial and timer checks, 29 December

The local copies of `mc6850.pdf` and `mc6840.pdf` match the
[manifest](sources.tsv). Page references below use the PDF page index.

### CCS 7710 receive word length

[B] Motorola [MC6850 pp. 6–8, Table 1 and Word Select](https://www.theoddys.com/acorn/semiconductor_datasheets/MC6850.pdf#page=6)
specifies zero on D7 for a seven-bit receive word. CR4 selects seven or
eight data bits across the eight CR4–2 combinations. A received `$C1`
therefore reads as `$41` in the first four formats and `$C1` in the last
four. The CCS path previously returned `$C1` in both cases.
`ccs7710_card` checks all eight formats at reset release, on direct
arrival and when an RDR read admits the next queued character. POM2
samples the format when a queued byte enters the register. [F] The host
queue has no serial bit timing. To resolve a mid-frame format change,
vary the control write against RxCLK on a board.

[B] [Sam Bassett, COMPUTE! 17, October 1981, p. 82](https://www.atarimagazines.com/compute/issue17/157_1_INTERFACING_THE_CCS_7710A_ASYNCHRONOUS_SERIAL_CARD.php)
describes the DT-127 printer driving the 7710A’s DB-25 pin 4 to control
transmission. Pin 20 signals presence. The primary evidence concerns a
driven line. [B] [TI SN75154 p. 1](https://www.ti.com/lit/ds/symlink/sn75154.pdf#page=1)
distinguishes two threshold configurations. An open cable can retain
the prior state in normal mode. Only fail-safe mode guarantees a high
output. [F] Verify the receiver threshold connections before assigning
a definite unplugged status. POM2 models a connected, ready printer.

### Passport receive overflow and BREAK

[B] [MC6850 pp. 8–9, Receiver Overrun](https://www.theoddys.com/acorn/semiconductor_datasheets/MC6850.pdf#page=8)
separates the loss of a character from the appearance of OVRN. With
receive IRQ enabled, an empty transmitter and active CTS and DCD, the
test sees `$83` while the valid byte waits. Reading it exposes `$A3`
with RDRF still set. A further data read acknowledges the error. With
no more bytes, status becomes `$02`. Reading status alone consumes nothing.
The test also restores the register on both sides of the first data read.

`PassportMidiCard::receiveMidi` now takes one completed frame. The slot
test delivers `$56` and `$57` 320 ticks apart without a data read. It
gets `$56`, an error and no second character. The slot IRQ stays asserted
through the first data read. The separate `Mc6850Acia::receive` helper
buffers unpaced bursts for up to 4,096 waiting bytes. It signals loss
when that queue fills and another byte is dropped. Queued characters
remain available after acknowledgement.
The host queue is excluded from snapshots. [F] The value returned by
the error acknowledgement and the IRQ sequence if software never polls
status still need a pin trace. See the [IRQ discussion on p. 6](https://www.theoddys.com/acorn/semiconductor_datasheets/MC6850.pdf#page=6).

[B] [MC6850 p. 8, Transmit Control](https://www.theoddys.com/acorn/semiconductor_datasheets/MC6850.pdf#page=8)
defines BREAK and transmit interrupt selection. [F] With a byte waiting
in an idle transmitter, POM2 starts shifting on release of BREAK, using
the same edge as an idle data write. At `$35`, 8N1 and two bus ticks per
clock, the expected duration in this model is 320 ticks. Advancing by
1, 10, 100, 320 or 500 ticks formerly produced 321, 330, 420, 640 or
820 ticks. All five now give 320. Probe TxD against the control write
to determine the physical start edge.

### Passport receive parity and framing

[B] [Motorola MC6850, Table 1 and pp. 8–9](https://www.theoddys.com/acorn/semiconductor_datasheets/MC6850.pdf#page=8)
defines the word formats, first stop check and parity of the received
word. In `testAciaReceiveSamples` the start has already been accepted.
Each row covers all 1,024 possible ten-bit patterns after that start.
Bit 0 arrives first. The oracle counts ones including the parity sample.

| CR4:2 | Format | Parity sample | First stop | Data mask |
|---|---|---|---|---|
| 000 | 7E2 | 7 | 8 | `$7F` |
| 001 | 7O2 | 7 | 8 | `$7F` |
| 010 | 7E1 | 7 | 8 | `$7F` |
| 011 | 7O1 | 7 | 8 | `$7F` |
| 100 | 8N2 | none | 8 | `$FF` |
| 101 | 8N1 | none | 8 | `$FF` |
| 110 | 8E1 | 8 | 9 | `$FF` |
| 111 | 8O1 | 8 | 9 | `$FF` |

9. Slot readback in 7E1 with RX IRQ enabled. Isolated MIDI `$81` and
   `$01` both yield data `$01`. Status must distinguish `$83` and `$C3`.
   The second assertion failed before this change.
10. State continuity. In 8E1 with RX IRQ disabled, data `$01` with a low
    parity bit and low stop produces `$53`. Switching to 8N1 with RX IRQ
    enabled and losing another character leaves `$D3` across save/load.
    The first read yields `$01` and exposes overrun (`$A3`).

[F] The model clears FE and PE when the character is consumed. Measure
status between that read and the next transfer, including during visible
overrun. For an isolated 8N1 MIDI byte the extra sample in 8E1 or 8O1 is
assumed high. Back-to-back starts, clock mismatch and start detection
require a timed line source. The desktop has no live input.

### Passport PTM

[B] [MC6840 Table 1, PDF p. 7](https://www.limpulsion.fr/upload/docs/6840.PDF#page=7)
lists RS0 read as a no-operation. It cannot replace the status read at
RS1 in the interrupt acknowledgement sequence. [F] Its bus value remains
unverified. [B] [Single-shot mode, PDF p. 13](https://www.limpulsion.fr/upload/docs/6840.PDF#page=13)
keeps timing out every clock at zero even when the output stays low.
`passport_midi` tests eight consecutive acknowledgements for both
16-bit and dual 8-bit zero latches. It makes no claim about output wiring.

## ImageWriter II recordings

[A] Scott Lawrence's [three recorded passes](https://github.com/BleuLlama/ImageWriterIISimulator/tree/e7c6df5346084e252371240220d8d8616652b4e7/Sounds)
are bundled with [attribution](../../../roms/printer_samples/README.txt).
The following results describe the decoded files. The 900–1000 Hz band
accounts for less than 0.1% of their power. It cannot be the dominant
band of these passes. The earlier estimate came from web-a2e [D]
(`printer-sound.js` at `345455a292`), citing work on an Epson LQ-300+II.

| Pass | Peak bin (Hz) | 900 ≤ Hz < 1000 | ≥ 5000 Hz | 90% of power below (Hz) |
|---|---:|---:|---:|---:|
| Draft | 9916.0 | 0.08% | 84.92% | 14362.6 |
| Medium | 10066.8 | 0.05% | 84.25% | 14093.5 |
| NLQ | 10056.0 | 0.07% | 81.98% | 14341.1 |

[The script](printer_spectrum.py) decodes to 44.1 kHz mono with FFmpeg
(8.1.2 here), subtracts each frame mean, applies a periodic Hann window
with 50% overlap and sums one-sided power over complete frames. The table
uses 4096 samples. Including 2048 and 8192, the two bands span 0.05–0.09%
and 81.90–85.75%. Draft's peak moves to 2874.7 Hz at 8192 samples.
[F] To tune the synthesised clicks, record isolated pin strikes, carriage
motion and paper feeds separately with a known microphone response.
These compressed passes combine sources. The synthesis settings stay unchanged.

## 6522 shift clock and PB7

[B] The [W65C22 Table 2-10, p. 20](https://www.westerndesigncenter.com/documentation/w65c22.pdf#page=20)
selects T2 for shift modes 001, 100 and 101 (ACR bits 4–2).
The disabled shift interrupt in free-running mode (§2.13.1) concerns
IFR2. The timer has a separate interrupt, IFR5.

[B] The [MOS 6522 die analysis, post 93995, §§15a–d](https://6502.org/forum/viewtopic.php?p=93995#p93995)
by ttlworks and Frank Wolf traces the [low counter load](https://6502.org/forum/download/file.php?id=15404)
and [high counter interrupt gate](https://6502.org/forum/download/file.php?id=15406).
The low byte rolls from zero to `$FF` and decrements the high byte.
On the next clock it reloads from T2L. Only an underflow of the high
byte sets IFR5, once per T2CH write. For an unchanged latch, internal
clock and starting bytes H and L, that takes `(H + 1) × (L + 2)` cycles.
The old full-width countdown took `256 × H + L + 2`. For `$0114`, the
flag now appears after 44 cycles instead of 278. The IRQ pin follows one
cycle later when enabled. Ordinary timed mode keeps the full-width count.

`via_t2_timing` replays the bus accesses of six
[VICE VIC-20 tests at SVN r46553](https://svn.code.sf.net/p/vice-emu/code/!svn/bc/46553/testprogs/VIC20/viavarious/).
With the optional library path it compares **14,336 samples** directly
to the six dumps, skipping the two-byte load addresses. It reads only
the rows the original tests load.

The same optional run checks all 65,536 initial counts in each of the
three T2 shift modes at eight elapsed times, before and after restoring
the timer and one cycle later. These 4,718,592 checks compare the counter,
flag and pin to the equation above. They add no hardware samples.

| Programs | Published reference | POM2 comparison |
|---|---|---|
| via10–13 | [A] gpz reports checking these against a VIC-20 in the [test notes](https://svn.code.sf.net/p/vice-emu/code/!svn/bc/46553/testprogs/VIC20/viavarious/readme.txt) | 4 × 8 × 256 port B reads, 14 cycles apart, vary DDRB7, ORB7, T1 and ACR. All agree. |
| via20–21 | [D] [via20](https://svn.code.sf.net/p/vice-emu/code/!svn/bc/46553/testprogs/VIC20/viavarious/via20.asm) and [via21](https://svn.code.sf.net/p/vice-emu/code/!svn/bc/46553/testprogs/VIC20/viavarious/via21.asm) with their reference dumps. The VIC-20 hardware note stops at via13. See also [VICE 6dab92f1](https://github.com/VICE-Team/svn-mirror/blob/6dab92f1876372341766a205a01423cefd4ae2b5/vice/src/core/viacore.c#L1552). | 2 × 12 × 256 IFR reads at 6 + 18n cycles after T2CH, acknowledged four cycles later. All agree after correcting T2. |

[F] Probe IFR5 on individual Rockwell and WDC parts for all three
shift modes, especially after changing ACR during a borrow. For the
PB7 question with a zero T1 latch, [mb-audit T6522_B](https://github.com/tomcw/mb-audit/blob/3b6eb43fa3cb8a8825011171649621d664f717a5/chip-6522.a#L2085)
samples the counter. The VIC-20 PB7 rows that start T1 load `$0100`.
A scope trace of PB7 with T1 at `$0000` remains outstanding.
The serial data pins, shifts and IFR2 remain unmodelled.

## Reproducing the checks

With the test build configured and the IIe and Liron firmware installed,
run these commands at the root of the checkout.

```sh
cmake --build build --parallel 5 --target test_smartport_35 test_uthernet_cs8900 \
  test_ssc_acia test_session_cards_net test_smartport_liron_parity
ctest --test-dir build --output-on-failure \
  -R '^(smartport_35_smoke|uthernet_cs8900_smoke|ssc_acia_smoke|session_cards_net|smartport_liron_parity)$'
cmake --build build --parallel 5 --target test_passport_midi test_imagewriter_escape \
  test_printer_sound test_uthernet2_w5100 test_ccs7710_card
ctest --test-dir build --output-on-failure \
  -R '^(passport_midi|ccs7710_card|imagewriter_escape|printer_sound|uthernet2_w5100_smoke)$'
python3 docs/audits/sources-research-2026-12-28/printer_spectrum.py
cmake --build build --parallel 3 --target test_via_t2_timing
build/tests/test_via_t2_timing .cache/pom2-evidence
```

The extended tests also run CP/M under `softcard_ssc_bterm`. Its Apple II+
fixture now selects the Disk II controller with the 556 timer, as
`SlotCardFactory` does for a slotted machine. The standalone constructor
had selected the IIc's IWM. The two-second deadline for returning to CP/M
after a keypress stays unchanged.

The two Le Chat Mauve screen tests also use a slotted IIe. With the
IIc timer, the Arlequin interpreter page fell out of the list of screens
stable for two seconds. Selecting the IIe controller restores all seven
screens. The Féline and Eve reference hashes and time limits are unchanged.
