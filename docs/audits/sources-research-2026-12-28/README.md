# Hardware evidence collected on 28 December 2026

POM2 now uses the [rev B IWM timers](#drive-enable-after-motor-off). The
[second pass](supplement.md) adds 112 items and documents the SSC/Liron
collision, delayed SERVEMOUSE and Epson bit 7 handling. The [hardware decisions](decisions.md)
cover Sony tach pulses, CS8900A link and receive status,
[collision counters](decisions.md#cs8900a-collisions-and-counter-reports),
[CFFA geometry](decisions.md#cffa-drive-geometry),
[ThunderClock firmware](decisions.md#thunderclock-plus-firmware),
[TMS9918A video](decisions.md#tms9918a-ports-and-sprites),
[MC6840 timer registers](decisions.md#mc6840-timer-registers),
[SN76489 transfers](decisions.md#sn76489-transfers-and-timing),
[AY envelope curves](decisions.md#ay-envelope-curves),
[Echo+ speech](decisions.md#echo-and-the-tms5220c),
[ten Z8530 checks](decisions.md#z8530-ten-checks-against-the-1986-manual),
6551 interrupts, the IIc
keyboard, Liron unit numbers, Epson graphics, Passport MIDI, ImageWriter II
recordings, the W5100, the MOS 6522 timers and the IIc serial clocks.
The combined [source list](sources.tsv) contains **268 files** across
ten topics. See [Using the catalogue](#using-the-catalogue) for offline search.

The [FX-80 nine-pin checks](decisions.md#fx-80-nine-pin-graphics)
use both volumes of Epson's FX Series manual, including the printed pattern.

On 29 December the [CCS handshake article](decisions.md#ccs-7710-receive-word-length) joined the collection.
The other additions include 11 [Sony controller records](decisions.md#sony-sense-lines),
13 [IIc serial sources](decisions.md#iic-serial-clocks) and 22
[VIA references](decisions.md#6522-shift-clock-and-pb7) with six
binary reference traces. After downloading the collection,
pass its directory to `test_via_t2_timing` to check the raw samples.
The [reproduction commands](decisions.md#reproducing-the-checks) also run
the measurement script on the three bundled ImageWriter II recordings.

## First pass

The most useful new result is a **measured IWM motor timeout with LATCH set**.
A second result gives POM2 a repeatable Disk II regression. The initial
collection changed documentation and tests. The table below includes the
subsequent changes to both IWM paths.

The first pass covered 107 local copies across ten topics.
It includes 65 PDFs, 16 images and 26 text snapshots. Sixteen of the snapshots
cover 430 Applefritter posts. This is a selection of public material, including
both pages of the IWM thread. Some other threads are partial. Alternate scans,
editions and mirrors can describe the same hardware or reproduce the same text.
A catalogue entry alone gives no grade.

Grades follow the [project conventions](../../conventions.md). [A] below
means an observation on physical hardware **reported by the named author**.
These were desktop checks against published results. No new measurements were
made on an Apple II. [B] applies to the specific document and revision cited.
Page numbers refer to the printed page or drawing sheet. PDF links count the
cover. OCR helps find a page. Check the image for pins, numbers and polarity.

## IWM

### Keyboard reset on the IIc

[B] Apple 050-0093-A routes RESET* from [keyboard J9 pin 29, sheet 5](https://downloads.reactivemicro.com/Apple%20II%20Items/Hardware/IIc/Technical/Apple-IIc-Schematic-Page-5.jpg)
to [IWM UD2 pin 23, sheet 3](https://downloads.reactivemicro.com/Apple%20II%20Items/Hardware/IIc/Technical/Apple-IIc-Schematic-Page-3.jpg).
The earlier audit identified J8, the 20-pin internal disk connector.
The DISKACTY cross-references
between J8-19 and J9-11 distinguish the two. The [PAL redraw, sheets 4 and 8](https://markfixesstuff.com/wp-content/uploads/2026/11/Apple-IIC-Pal-050-0093-A-Schematic-Redrawn.pdf#page=8)
also identifies J9. This corrects the [20 December audit](../bug-hunt-2026-12-20.md)
and two code comments. [F] Verify continuity on other board revisions.
The IIc Plus has its own MIG reset path.

### Drive enable after motor-off

[Apple's rev 19 specification, p. 8](https://www.brutaldeluxe.fr/documentation/iwm/apple2_IWM_Spec_Rev19_1982.pdf#page=14)
and [drawing 343-0041-A, sheet 10](https://www.brutaldeluxe.fr/documentation/iwm/iwm_198301.pdf#page=10)
give the long count with bit 0 clear. They qualify the count when bit 0 is set.
[US 4,742,448, col. 6](https://www.brutaldeluxe.fr/documentation/iwm/apple2_IWM_PATENT1988.pdf#page=8)
describes the shorter period. All three are [B], read as page images.

[A] UncleBernie used a [fixture with a slowed clock](https://www.applefritter.com/content/iwm-reverse-engineering)
and a [rev B IWM from a Mac Plus](https://www.applefritter.com/content/iwm-reverse-engineering#comment-108185).
The observations are counts of **FCLK periods**. Durations below are conversions
at 7,159,090 Hz. The fixture did not measure floppy spindle coast time.

| Mode | [B] Published design | [A] Reported result | POM2 |
|---|---|---|---|
| MOTIM clear, LATCH clear | 8,388,608 ± 100 FCLK | [Post 46](https://www.applefritter.com/content/iwm-reverse-engineering#comment-109195) gives 8,322,817 or 8,322,818 after power-up and reset with no other activity. [Post 74](https://www.applefritter.com/content/iwm-reverse-engineering?page=1#comment-111007) gives 8,322,815 in a mode comparison. About 1.163 s, outside the stated tolerance. | Both paths now use 1,188,974 stock cycles. This replaces the nominal 1.172 s. |
| MOTIM clear, LATCH set | Patent gives 0.5 ms. Specification leaves the count open. | [Post 74](https://www.applefritter.com/content/iwm-reverse-engineering?page=1#comment-111007) gives **4,063 FCLK**, about 568 µs. LATCH (bit 0) selects it independently of ASYNC (bit 1). | Both paths now use 581 stock cycles. Previously the IWM used 500 µs and the 5.25-inch shadow used the long delay. |
| MOTIM set | Bit 2 disables the timer. | Post 74 reports the bypass in both cases. | Both paths bypass it. |

[The shared timer](../../../src/IWMDriveTimer.h) uses the post 74 counts.
Seven FCLK periods elapse per stock cycle. Rounding up gives the first
observable cycle at or after expiry. All three reported long counts lead
to the same cycle. The [direct IWM](../../../tests/iwm_device_smoke_test.cpp)
and [5.25-inch tests](../../../tests/diskii_motor_coast_test.cpp) check
the boundaries for modes `$00`–`$07`. A Disk II controller without an IWM
retains its analogue 556 delay.

**Next measurement [F].** Record L4 clear, FCLK, /ENBL1 and /ENBL2, with
mode bytes `$00` through `$07`, first after reset, then after a known read
and write. Repeat on identified A and B parts. The exact starting conditions
of the published counts differ. The author later [tested a range of
timeouts](https://www.applefritter.com/content/iwm-reverse-engineering?page=1#comment-111466).
The reports do not establish that SmartPort firmware requires a precise count.

### Read path

| Question | Evidence and consequence |
|---|---|
| Mode decode and status echo | [B] Rev 19 [pp. 7–9](https://www.brutaldeluxe.fr/documentation/iwm/apple2_IWM_Spec_Rev19_1982.pdf#page=13) supports the selection by A0/L7/L6 and MOTOR-ON, plus mode bits 0–4 in status. Previously the comments at `IWMDevice::modeW` and the 5.25-inch shadow pointed to MAME [D]. |
| First byte and clock phase | [B] [Bailey, 29 Nov 1983, sheet 1](https://www.brutaldeluxe.fr/documentation/iwm/iwm_19831129.pdf#page=1) advises flushing one byte because the read logic is not reset. [A] [Post 12](https://www.applefritter.com/content/iwm-reverse-engineering#comment-107484) and [post 41](https://www.applefritter.com/content/iwm-reverse-engineering#comment-108185) describe variable slow-clock phase after RESET. [F] The first data value still needs a capture after a known byte. Zero in POM2 is deterministic initialization. |
| D7 after a valid asynchronous read | [B] Rev 19 [p. 3](https://www.brutaldeluxe.fr/documentation/iwm/apple2_IWM_Spec_Rev19_1982.pdf#page=9) gives 14 FCLK. [A] [Post 43](https://www.applefritter.com/content/iwm-reverse-engineering#comment-108225) reports 14 and occasionally 15 on rev B. [Post 45](https://www.applefritter.com/content/iwm-reverse-engineering#comment-108612) leaves the cause open. Sweep RDDATA against /DEV before adding a condition to `controlAccess`. |
| Close read pulses | [B] Rev 19 [p. 4](https://www.brutaldeluxe.fr/documentation/iwm/apple2_IWM_Spec_Rev19_1982.pdf#page=10) gives nominal half windows of 14/7/16/8 FCLK for mode bits 4–3 = 00/01/10/11. [A] [Post 14](https://www.applefritter.com/content/iwm-reverse-engineering#comment-107575) reports two pulses 10 FCLK apart on rev A in slow 7M. Post 41 reports filtering on rev B. POM2 omits edges during its half window. [B] Rev B ignores edges closer than 5/6 FCLK (fast 7M/8M), twice that in slow mode (Apple 343S0061-A sheet 53). [A] On rev A such an edge shifts a 1, down to 6 FCLK in slow 7M (posts 14 and 16). On rev B, an edge between the filter and the half window remains [F]. |

## Disk II

[A] S. Elliott's [Monitor capture and explanation, post 71](https://www.applefritter.com/content/iwm-reverse-engineering?page=1#comment-110997)
use an original Disk II controller, a Floppy Emu on drive 1 and a conventional
20-pin drive on drive 2. See `disk-phi1.png`. The second sequence holds Q6
high while toggling phase 1. The motor-off delay is still running.

| Access, in order | Observed value used by the test |
|---|---|
| `$C0E9 $C0ED $C0EB` | Enable, set Q6 and select drive 2. |
| `$C0EE` | `$00` on a writable disk. |
| `$C0E3 $C0E8` | `$FF` on the second access with phase 1 high. |
| `$C0E2` | `$7F` on the very read that clears phase 1. The Floppy Emu in the first sequence returned `$FF`. |

[Regression](../../../tests/diskii_drives_off_test.cpp) in `testLiveLatch`
uses temporary writable NIB images and 64-cycle spacing. It checks those three
bytes in the byte gate and P6 paths. It does not measure nanoseconds, exercise
an IWM, establish a floating WPT value after the timer expires, or cover
19-pin UniDisk/DuoDisk wiring.

## Sony 800K

[The tachometer check](decisions.md#sony-800k-tachometer) now covers all
five speed zones, including the end of each revolution.

[B] The Bitsavers filename starts with `669`. The [drawing title block](https://www.bitsavers.org/pdf/apple/disk/sony/MP-F51_specs/669-0452-A_800K_Double-Sided_ERS_Sep86.pdf#page=1)
reads **699-0452-A**. [Sheets 17, 19 and 20](https://www.bitsavers.org/pdf/apple/disk/sony/MP-F51_specs/669-0452-A_800K_Double-Sided_ERS_Sep86.pdf#page=17)
support the drive-present and two-sided signals, /WRTPRT low for an empty or
protected drive, and 60 tach pulses per revolution. Two model limits matter
when reading `Sony35Drive.cpp`. /CSTIN can be low with an empty mechanism
in the inserted position. /TK0 is latched outside power save. POM2 answers
from medium presence and head position.

[Sheets 27–28](https://www.bitsavers.org/pdf/apple/disk/sony/MP-F51_specs/669-0452-A_800K_Double-Sided_ERS_Sep86.pdf#page=27)
bound a one-track move at 36 ms inside a speed zone or 152 ms across zones.
They bound /READY at 600 ms after MotorOn and 1 s after insertion. [F] Record
/STEP, /READY and /TACH across a zone boundary for actual delays. Using the
maxima as typical values would misrepresent the evidence.

## Inputs and cards

| POM2 location | What the source supports | Limit |
|---|---|---|
| `PaddleInputs.h` | [B] Sather, *Understanding the Apple IIe*, [p. 7-7](https://dmcmillan.co.uk/blog/apple-iie-without-a-keyboard/Understanding_the_Apple_IIe.pdf#page=175) and [p. 7-10](https://dmcmillan.co.uk/blog/apple-iie-without-a-keyboard/Understanding_the_Apple_IIe.pdf#page=178). PB0/PB1 use 470 Ω pull-downs on the **keyboard** shared with the two Apple keys. | No inference about PB2 or a detached keyboard. |
| `PaddleInputs::kStopCounts` | [A] nick3092's [two sticks](https://www.applefritter.com/content/iie-joystick-issue) reached 244 and 233 on a IIe, both 255 on a IIc. [Replacing C37](https://www.applefritter.com/content/iie-joystick-issue#comment-97093) with about 23 nF gave 255 and about 249 on the IIe. | PREAD saturates. To test 306 counts, time the 558 pulse directly. |
| `CassetteDevice.cpp` | [A] UncleBernie's [part 4](https://www.applefritter.com/content/down-apple-cassette-interface-rabbit-hole#comment-97550) names a real IIe. `iie-hysteresis.jpg` reads 87.6 mV at the comparator. [Post 7](https://www.applefritter.com/content/down-apple-cassette-interface-rabbit-hole#comment-97521) reports 81.4 mV on a clone. | Confirms the existing comment. Neither number sets a threshold for uncalibrated audio files. |
| `M6502.h` | [A] [j3356, post 3](https://www.applefritter.com/content/apple-iie-transwarp-problem#comment-87407) removed an R65C02P4 from a TransWarp. This corroborates the v1.4 board photo cited in the source. | Revision unspecified. The post does not test opcodes. |
| `MockingboardCard::resetCard` | [B] [Arnold's schematic](https://wiki.reactivemicro.com/images/4/4a/Mockingboard_Schematic_Arnold.pdf) shows D1/D2 between RST and PB2 on U1/U4 pin 21. The [2019 kit guide](https://wiki.reactivemicro.com/images/2/24/Mockingboard_Assembly_Guide_2019.pdf) pp. 1, 5 identifies the 1N4148s. | Clone only. The December 1983 CALL-A.P.P.L.E. article was unavailable. Check original Sweet Micro revisions separately. |
| `CffaCard::deviceSelectRead/Write` | [B] [CFFA Manual 2.11, Table 9 pp. 38–39](https://dreher.net/projects/CFforAppleII/downloads/CFFA_Manual_2.11.pdf#page=38). Read low at `$C0n8` then latched high at `$C0n0`. Write high first and commit with low. | Undriven bytes during masked reads remain [F]. |
| `Cs8900aDevice.cpp` | [B] [DS271F2, Table 12](decisions.md#cs8900a-interface-selection) resolves interface selection. [Table 13](https://www.bitsavers.org/components/crystalSemiconductor/_dataSheets/CS8900A-ds_200401.pdf#page=42) pp. 42–43 and Table 18 p. 75 locate the frame buffers and I/O words. Figs. 16 and 18, pp. 49 and 76, give the event and PacketPage pointer fields. | The first appearance of 10BT after reset and auto-increment on a lone byte access need hardware checks. |
| `W5100Device.cpp` | [B] [W5100 v1.2.8](https://docs.wiznet.io/img/products/w5100/W5100_DS_V128E.pdf#page=37) pp. 24, 34, 36 gives the `$55` allocation defaults and RECV updating `Sn_RX_RSR`. The `Sn_RX_RD` heading says zero and the prose says random. | [C] [WIZnet’s driver](decisions.md#w5100-receive-capacity) confirms initialization on OPEN. POM2 starts at zero as in [D] AppleWin `d3c98bae`. [F] Compare reads immediately after reset and after OPEN. |

## Verification

The following 11 CTest targets passed on this checkout. The Disk II capture
ran through both paths with the P6 ROM present. The W5100 test needs a
local loopback listener. These tests cover the model and its regression
fixtures. Only the observations explicitly marked [A] come from hardware.

- Storage and reset — `diskii_drives_off`, `diskii_motor_coast`, `iwm_device_smoke`,
  `sony35_iwm_read_path`, `smartport_35_smoke`, `cffa_card_smoke`.
- Input, CPU and sound — `input_io_smoke`, `transwarp_card`, `mockingboard_smoke`.
- Network — `uthernet_cs8900_smoke`, `uthernet2_w5100_smoke`.

## Using the catalogue

[The manifest](sources.tsv) records the topic, local filename, title, SHA-256
and source URL. Third-party files stay under `.cache/pom2-evidence/` outside
Git. Open `index.html` there to search the local collection by keyword.
Results link to matching PDF pages and forum posts. The local `README.md`
also links each copy and its search text. The hashes cover
the original binary bytes or Scrapling's UTF-8 text snapshots. Forum snapshots
retain the post ID, number, author, date and body. Live sidebars are omitted.
PDF text and OCR extracts under `text/` are local search aids outside the
manifest. Diagrams and equations may be missing from them.

Run from the repository root. Verification is offline and needs only Python 3.

```sh
python3 docs/audits/sources-research-2026-12-28/fetch.py
rg -n '4063|110997' .cache/pom2-evidence/iwm-re2.txt
```

To restore missing originals or text snapshots, use the same Scrapling version.
Omit the filenames for the whole manifest. The fetcher waits at least ten
seconds between Applefritter requests. It keeps existing copies, reports
missing or changed files and refuses to substitute different content.
The full library takes about 2 GB before indexing. The largest scans can
take several minutes each. Local search extracts are excluded from the download.

```sh
uv run --python 3.12 --with 'scrapling[fetchers]==0.5.4' \
  docs/audits/sources-research-2026-12-28/fetch.py --fetch iwm19.pdf disk-phi1.png
```

Once all originals are in place, rebuild the local Markdown and HTML
catalogues with the command below. It checks every hash and reuses local
transcripts. If Poppler's `pdftotext` is available, it also extracts missing
PDF text layers. Selected pages were transcribed with Tesseract locally.
Those OCR results are optional and are not recreated by this command.
Search coverage therefore varies between copies of the library.

```sh
python3 docs/audits/sources-research-2026-12-28/catalog.py
```
