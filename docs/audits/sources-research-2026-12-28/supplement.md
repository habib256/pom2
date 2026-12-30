# Apple II hardware evidence, second pass · 28 December 2026

POM2 uses the [reported IWM rev B intervals](README.md#drive-enable-after-motor-off),
reproduces the SSC/Liron conflict and applies Epson bit 7 commands to
graphics and parameters. Both mouse implementations retain a pending
motion IRQ until service in the tested cases.

[Grades](../../conventions.md) apply to individual claims. Here [A] means a
physical observation by the credited tester. We inspected the published
results and ran POM2 locally. We did not perform new hardware measurements.

## Two cards driving $C800

[A] In [arekkusu42’s report, with hardware tests by @retro-mike](https://github.com/mamedev/mame/pull/15619),
the [Apple II+ INTC8ROM screen](https://github.com/user-attachments/assets/eae41743-6661-437a-9b6b-26d417eaee02)
shows the first two bytes at $C800. Compare the diagonal entries for slots
1 and 5 with the two intersections of those slots.

| Selection | Bytes on the II+ |
|---|---|
| Super Serial Card in slot 1 | `20 9B` |
| Liron in slot 5 | `20 EE` |
| Both, in either order | `20 8A` |

The result matches `9B AND EE = 8A`. [SlotBus](../../../src/SlotBus.cpp)
now keeps both cards selected for this pair and combines the bytes on
each read. [D] Other pairs retain the first claimant, following MAME
`apple2e.cpp` at `mame0289`. Other intersections on the same screen show
one card’s value. The matrix gives no general rule for all pairs.
(Later, 2026-12-30: its nine other pairs follow one rank, SSC or Liron, Grappler+,
Grappler, Videoterm; POM2 follows it.)

The [regression](../../../tests/c800_release_test.cpp) loads both ROMs,
reads the bytes through the CPU memory map and checks both orders. A
debugger peek leaves the enables intact. A snapshot can preserve two
enables, and restoring an older single-owner record clears the second.
Accessing `$CF00` releases the SSC alone. Accessing `$CFFE` releases both.

[F] Extending the AND to the rest of the overlapping ROM and to other
board or firmware revisions is an inference. Dump the two cards separately
and together in both orders, reselecting after each releasing address.
Record board revisions and identify the ROMs.

[B] Apple II Miscellaneous TN #3, [November 1988, PDF p. 385](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Companies/Apple/Documentation/Apple%20II%20Technical%20Notes%201989-09.pdf#page=385),
describes a collision with the UniDisk 3.5 controller when entering the SSC
through Pascal. Apple recommends accessing $CFFF first. [C] There is already
a `STA $CFFF` on the BASIC path of SSC ROM 341-0065-A, at $Cn1B (offset
$71B). The entry path matters.

[A] The [II+ CLRROM result](https://github.com/user-attachments/assets/4d7ad96b-4b47-40b3-a7eb-bc85124ecd7a)
also separates the release address from the byte returned by that read.
The SSC releases from $CF00 and returns $FF. The Grappler+ does so from
$CFF0. The Videx, Grappler and Liron release from $CE00, $CFF0 and $CFFE
respectively and give floating-bus results. A **Buffered** Grappler+ on
[an enhanced IIe](https://github.com/mamedev/mame/pull/16814) returned ROM
data on the [release cycle](https://github.com/user-attachments/assets/71016c9f-5eb6-4db4-b237-c7b866aff9d4).
Keep these distinct in [SlotPeripheral](../../../src/SlotPeripheral.h).
Search the catalogue for `CLRROM`, `SLOTROM` or `INTC8ROM`. The 15 images
are the hardware examples from those reports. Emulator screenshots were excluded.

## Mouse interrupt after a delay

[B] The [AppleMouse II manual, printed pp. 46–47](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/io/AppleMouse%20II%20User%27s%20Manual.pdf#page=59)
associates the interrupt with the end of screen refresh. SERVEMOUSE returns
carry clear for a claimed interrupt and updates $0778 plus the slot number.
READMOUSE clears bits 1–3 there. The test checks for a clear motion bit
before the final movement so a stale result cannot pass.

[B] Apple Mouse TN #4, [November 1988, PDF p. 410](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Companies/Apple/Documentation/Apple%20II%20Technical%20Notes%201989-09.pdf#page=410),
describes a late SERVEMOUSE clearing an interrupt while returning status
$00 and carry set. The note gives a one-frame limit and no ROM identifiers.

[C] [The low-level test](../../../tests/mouse_card_smoke_test.cpp) runs the
341-0269 MCU and 341-0270-C slot ROMs with an Apple II+ ROM. It shares a
[delayed service check](../../../tests/MouseLateService.h) with the
[high-level implementation](../../../tests/mouse_card_applewin_smoke_test.cpp).
In slot 4, mode `$03`, the test generates a single motion, then waits for
IRQ assertion. It calls SERVEMOUSE immediately, after one NTSC frame
(17,030 cycles), three frames or 60,000 cycles in separate trials. There
is no intervening READMOUSE. Both implementations keep IRQ asserted,
return carry clear, set only the motion bit among bits 1–3 of `$077C`
and release IRQ. A second call returns carry set. POM2 therefore retains
the pending motion for this ROM pair. A one-frame timeout would break
agreement with the emulated firmware.

[F] The discrepancy remains open. On a board with both ROMs identified,
record IRQ, carry and $077C for a single motion, then a stationary mouse,
with service in the first frame and again in a separate run after three
frames. Count from IRQ assertion. Record the video standard. Varying the
source of the IRQ separately would check whether the warning is mode-specific.
The emulated observation cannot establish this for all physical cards.

## Memory Expansion Card

[B] Memory Expansion Card TN #1, [PDF p. 371](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Companies/Apple/Documentation/Apple%20II%20Technical%20Notes%201989-09.pdf#page=371),
explains the RESET gate in [SlinkyCard](../../../src/SlinkyCard.h).
The registers become accessible again on a reference to the $Cn00 page.
[F] The pointer value is a separate question. Save a nonzero pointer, reset,
reselect the card without running the boot code, then read the address bytes.

[B] The [next page](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Companies/Apple/Documentation/Apple%20II%20Technical%20Notes%201989-09.pdf#page=372)
acknowledges a CMP in place of CPY. [C] Each of the seven slot pages in
341-0344A has `A9 01 A4 42 C9 04 B0 2C` at $Cn5A. The CMP itself is at
$Cn5E. Preserve that firmware quirk when comparing a high-level implementation.
Apple distinguishes the corrected expandable IIc.

[B] [RAMFactor v1.5, printed p. 45](https://downloads.reactivemicro.com/Apple%20II%20Items/Hardware/RAMFactor/RAMFactor%20v1.5.pdf#page=50)
documents a carry to the next address byte when bit 7 falls on a write.
[E] S.Elliott [describes this for Apple](https://www.applefritter.com/content/apple-ii-memory-expansion-card-technical-reference-manual#comment-101286)
and [points to RAMFactor](https://www.applefritter.com/content/apple-ii-memory-expansion-card-technical-reference-manual#comment-101299).
[Apple’s Appendix B](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/storage/memory/Apple%20II%20Memory%20Expansion%20Card%20-%20User%27s%20Manual.pdf#page=21)
covers the call interface. It does not settle carry on the 670-0024.
[F] Set the low, middle and high bytes to $80, $00, $00 in order. Write
$00 to the low byte. Read the middle byte before touching the data port.
A result of $01 would show carry. POM2 currently returns $00.

## Sound cards

[B] [Bill Garber’s 2004 rev. 1 schematic](https://downloads.reactivemicro.com/Apple%20II%20Items/Hardware/Mockingboard_A/Technical/Mockingboard%20Schematic.gif)
and [T. Arnold’s 2010 v1.0 schematic](https://wiki.reactivemicro.com/images/4/4a/Mockingboard_Schematic_Arnold.pdf)
show different Mockingboard clones. Both use PB0 for BC1 and PB1 for BDIR.

| Sheet 1 | AY reset | VIA pin 21 |
|---|---|---|
| Garber | PB2 alone | U1 to /IRQ, U3 to /NMI |
| Arnold | PB2 with D1/D2 on the reset paths | U2 and U5 to /IRQ |

[POM2](../../../src/Mockingboard.h) routes both VIAs to IRQ. [F] For a
specific original board, identify the revision, trace both VIA outputs and
observe AY reset during a machine reset. A drawing for a clone cannot
establish which components were fitted to another board.

## Disk II

[A] [lukazi, Applefritter post 12](https://www.applefritter.com/content/capturing-disk-data-signals-using-logic-analyzer#comment-103442)
published a [24 MHz capture](https://www.applefritter.com/files/styles/95-percent/public/2023/06/29/Sample.png?itok=WKpwyJvh).
The upper trace is the original disk. The author estimates P1 about 0.5 µs
early and P2 about 1 µs late. G1 and G3 still represent adjacent ones.
G2 contains an intervening zero. The lower trace is a reconstruction.
[C] The four/eight-cycle decision rule in
[the sequencer](../../../src/DiskIICard_Sequencer.cpp) comes from probing
the P6 PROM in POM2. [F] A timestamped capture paired with the decoded
read data would allow a test near the cutoff. The published illustration
does not supply those samples.

[A] sicklittlemonkey’s [22 September 2024 correction](https://github.com/AppleWin/AppleWin/issues/926#issuecomment-2366797086)
and [28 September repeat](https://github.com/AppleWin/AppleWin/issues/926#issuecomment-2380644761)
describe PH0 still changing with the drives off. The three `disk926` files
document the connector and setups. They contain no raw logic-analyzer data.
[B] [Sather, printed p. 9-13](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/machines/understanding%20the%20apple%20ii.pdf#page=243)
distinguishes the sequencer control flip-flops from the held data register.

## Epson eighth bit

[B] The nine-pin [ESC/P reference, C-211](https://files.support.epson.com/pdf/general/escp2ref.pdf#page=218)
and [C-213](https://files.support.epson.com/pdf/general/escp2ref.pdf#page=220)
apply `ESC =` and `ESC >` to incoming data, including bit images.
The [FX-80 manual, printed p. 77](https://www.bitsavers.org/pdf/epson/printer/P8294014-0_FX80_Users_Manual_1983.pdf#page=108)
confirms that the FX still recognises escape codes with bit 7 forced on.
[ImageWriter](../../../src/ImageWriter.cpp) now applies the selected
state to binary parameters, both length bytes and the graphics columns
on the FX-80 and MX-80 Graftrax-Plus. `ESC #` restores normal handling.

The [Graftrax-Plus manual, p. 7-2](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/printers/epson-mx-printer-manual-with-graftrax-plus.pdf#page=87)
identifies a limitation for `ESC D` with the high bit forced on. The
[FX Series manual, p. 292](https://files.support.epson.com/pdf/fx80__/fx80__u1.pdf#page=47)
identifies `ESC K` on the MX III. POM2 treats these commands as invalid
in that state on the Graftrax-Plus. [F] The [parser](../../../src/ImageWriter_EscP.cpp)
drops the opcode. Send a printable suffix on a physical MX and check
which bytes the printer consumes before resuming text.

[Tests](../../../tests/imagewriter_escape_test.cpp) compare rendered
dots, the transition back to text, line spacing and the MX/FX distinction.
They check that the RX profile remains unaffected. The archived [changes
document, printed p. 21](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/printers/Epson%20MX-80%20Graftrax%20Plus%20Changes%20Document.pdf#page=17)
describes Graftrax-80 firmware despite its filename. It uses `ESC J` for
graphics. Its speed ratio cannot settle Graftrax-Plus timing.

## Printer and serial cross-checks

| Document checked on the page image | What it establishes |
|---|---|
| [B] [Super Serial Card errata, December 1996](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/io/super_serial_card/Apple%20II%20Super%20Serial%20Card%20-%20Errata.pdf) | The correction to p. 54 enables receive interrupts with command bit 1 clear. This agrees with `SuperSerialCard.h`. |
| [B] [Apple Dot Matrix Printer, p. 59](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/printers/Apple%20Dot%20Matrix%20Printer%20User%27s%20Manual%20Part%20I%20-%20Reference.pdf#page=71) and [p. 61](https://mirrors.apple2.org.za/ftp.apple.asimov.net/documentation/hardware/printers/Apple%20Dot%20Matrix%20Printer%20User%27s%20Manual%20Part%20I%20-%20Reference.pdf#page=73) | The DMP accepts programmable vertical tabs. SW1-4 selects 66 or 72 rows, with excess rows ignored. POM2 uses the default form length as a proxy for SW1-4. The test loads 80 rows at eight lines per inch and checks for 8.25 or 9 inches. |
| [B] [Epson MX-80 Type II, PDF p. 86](https://files.support.epson.com/pdf/mx802_/mx802_u1.pdf#page=86) | Bit-image printing is unidirectional. [F] Measure a full graphics line and carriage return separately before deriving their durations from the text rate. |

## Coverage and verification

Scrapling 0.5.4 added **83 PDFs, 22 images and seven Applefritter text
snapshots** containing 118 posts. At the end of this pass the [manifest](sources.tsv) held
219 files, including 148 PDFs and 548 posts across 23 forum snapshots.
The previous 107 entries are intact. SHA-256 distinguishes files, while
different editions may overlap. Two AY-3-8913 downloads produced identical
renderings on all ten pages and only one was retained.

This is a targeted collection. A ReActiveMicro Echo Plus page returned
HTTP 404 and an iFixit link returned HTML instead of a PDF. Neither is
catalogued. The ECHO II manuals describe a separate product. The search
index covers titles, forum posts, embedded text and selected OCR pages.
Use the [catalogue instructions](README.md#using-the-catalogue) to verify or
restore the files. Scans, snapshots and search data stay outside Git.

All **25 targeted CTest cases passed** after the model changes. The SSC
and Liron firmware, mouse ROMs and Disk II P6 PROM were present. The
[SmartPort test](../../../tests/smartport_hub_warm_reset_test.cpp) checks
the last enabled and first disabled cycles at the Sony drive for both
IWM delays. The tests exercise POM2. Only observations on physical
hardware qualify for [A].

To repeat the selection after building the test targets, run from the
repository root with the local fixtures installed.

```sh
bus='slot_bus_smoke|c800_release|mem_paging_latch_snapshot|iie_memory_smoke|slinky_card'
cards='mockingboard_irq_delivery_smoke|ssc_acia_smoke|mouse_card_smoke|mouse_card_applewin_smoke'
iwm='iwm_device_smoke|iwm_mig_snapshot|sony35_iwm_read_path|smartport_hub_warm_reset|liron_chain|iicplus_accelerator'
disk='diskii_motor_coast|diskii_drives_off|diskii_own_sequencer|dos33_save_smoke|iic_diskii_no_iwm_conflict'
print_tests='imagewriter_escape|imagewriter_smoke|printer_screen_dump|parallel_cards|grappler_printer_state'
ctest --test-dir build --output-on-failure -R "^($bus|$cards|$iwm|$disk|$print_tests)$"
```
