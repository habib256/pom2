# Compatibility corpus

`pom2_corpus` boots every title of `corpus.manifest` headless, plays its
script, hashes the frame at each `check` and compares it with
`corpus.expected`. It prints a pass rate that can be compared between
versions ([VALIDATION-006](../../docs/backlog/validation.md#validation-006)).

```bash
cmake --build build --target pom2_corpus
build/pom2_corpus                          # every title, from the source tree
build/pom2_corpus --tag ci                 # what ctest runs (corpus_ci)
build/pom2_corpus --title dix-auto --frames /tmp/f   # one title, frames as PNG
build/pom2_corpus --report docs/audits/corpus-<date>.md
build/pom2_corpus --bless                  # record this run's frames
```

Exit 0: nothing failed. Exit 1: a frame changed, a check is unrecorded, or a
setup or scripted disk swap failed. Exit 2: usage or manifest error, an
unreadable expectations file, or an expectations file (`--bless`) or a report
(`--report`) that could not be written.
Exit 77: no title could run (also with `--bless`).

## What a check compares

A check records `Core::renderFrame()` from the SDK facade
(`include/pom2/core.hpp`): POM2's composite colour table, drawn on the CPU from
the last video frame the beam finished, beam-raced splits included. It is
**technical evidence that a frame did or did not change**. It is not the
picture the application shows, which goes through the OpenEmulator shader and
the CRT pass ([SDK § Rendering](../../docs/SDK.md#rendering)), and it does not
say whether a frame is *right*. A human decided that when the check was
blessed, by looking at the `--frames` output.

A frame depends on the firmware as much as on POM2. Every expectation carries
the **firmware fingerprint** of its run: SHA-256 over the name and contents of
each dump loaded (system ROM, character ROM, and the Disk II PROMs or mouse
ROMs when the title uses them). A run with other dumps **skips** the title
and names both fingerprints. It does not fail it.

The runner uses the facade's machine: single-threaded, no wall clock, cards
attached through the SDK calls, and a SmartPort with no mechanical timing.
Two runs of one build give identical hashes. A change to the CPU, the video
scanner, a card's timing or the renderer can change them. That is the point:
a check that changes is a question to answer, either a regression or an
improvement to re-bless.

## Workflow

1. A check fails: run the title with `--frames DIR` and look at the PNGs.
2. A regression: fix it. An improvement, or a change to the picture you have
   checked by eye: run `--bless` (all titles, or `--title ID`) and commit
   `corpus.expected` with the change that moved it, saying why.
3. A release candidate: run it in full with `--report
   docs/audits/corpus-<date>.md` and commit the report. That is the
   per-version record.

Media are **copied** to a scratch directory before they are mounted, so a
guest that writes never touches the tree. A title whose media is absent is
skipped and names the file. `tools/fetch_test_media.py` fetches the archived
ones. A `sha256=` on a media line skips the title when the file differs.

## Videoterm and Mockingboard checks

The Videoterm boot test accepts [Dongsu Jang's Videx Hangul disk](https://github.com/iolo/videx-hangul/blob/main/videxhangul.dsk).
It extracts the alternate character ROM from the DOS 3.3 disk, boots the
program on a ][+ and checks the first Hangul syllable on the card's display.
To use the same ROM in the desktop Slot Configuration, extract the raw
payload with `build/pom2_dos33 videxhangul.dsk get "VIDEX HANGUL CR" hangul.bin`
and set it as the alternate ROM.

```sh
cmake --build build --target test_videx_videoterm_boot
build/tests/test_videx_videoterm_boot --hangul /path/to/videxhangul.dsk
```

The Mockingboard check takes [bech-t's a2mb-test.dsk at the pinned revision](https://github.com/bech-t/a2mock_sndlib/blob/80dc612e105fcac47aa960f47f8627a77717f77e/build/a2mb-test.dsk).
On an NTSC //e with an A/C in slot 4, it compares the six-voice VGM byte for
byte via SHA-256 and checks that the 50 Hz IRQ demo reports zero lost ticks.
The VGM is a POM2 regression reference for the register values and their
sample positions. The script accepts `--rom` and `--prom` when the firmware
files are outside `roms/`.

```sh
cmake --build build --target pom2_headless
python3 tests/corpus/check_bech_mockingboard.py /path/to/a2mb-test.dsk
```

## Manifest grammar

One statement per line. `#` starts a comment, and indentation is free.

```
title <id> <profile> [tag ...]       # starts a title; profile = ii, ii+, iie-u,
                                     #   iie, iic, iic+, iie-u-pal, iie-pal, iic-pal
diskii    <1|2> <path> [sha256=<hex>]  # Disk II, slot 6 (Apple's PROMs when in
                                       #   roms/, else POM2's own)
smartport <1|2> <path> [sha256=<hex>]  # 3.5" SmartPort, slot 5 (the //c+'s own drives)
hdd       <1|2> <path> [sha256=<hex>]  # ProDOS hard disk, slot 7
mockingboard <slot> [ac|soundii|megaaudio]
mouse        <slot> [apple|applewin]
rgb          <slot> [feline|iic]       # Le Chat Mauve
boot <slot>|cold                       # default: cold boot, the ROM's own scan
pal-monitor  <jvc_tm1010pn|philips_cm8802>  # a PAL //e's monitor (unnamed: the SDK's, JVC)
cross-colour <0-1>                     # its cross-colour amount (unnamed: the SDK's, 0.5)

run   <seconds>                        # emulated seconds, at the profile's clock
key   <RETURN|LEFT|RIGHT|UP|DOWN|ESC|SPACE|TAB|DELETE|c|$hh>
type  "<text>"                         # pasted; \r \n \t \\ \" escapes
check <name>                           # hash the frame now
swap <1|2> <path> [sha256=<hex>]        # replace an initially mounted Disk II
                                      # disk at this point, without reboot
```

The parser refuses an unknown keyword, a duplicate title or check, a slot
outside 1-7, a drive other than 1-2, an empty media path, an unknown key or
card model, a cross-colour amount outside 0-1, a second `boot`, `pal-monitor`
or `cross-colour` line in one title, and a title with no check. Each refusal is
pinned in `corpus_manifest`. An unknown profile or PAL monitor name is
refused by `pom2_corpus` when it loads the manifest (exit 2, naming the line).

`pal-monitor` and `cross-colour` are the desktop's CRT Settings ▸ Monitor
(settings `pal_monitor`, `pal_cross_colour`), set through the SDK. They act
only on a PAL //e (`iie-u-pal`, `iie-pal`) in the composite colour picture;
a title that names neither renders with the defaults every recorded frame
was taken with. The `ii` profile runs the SDK's `Machine::AppleII`, whose
colour-burst window is the one before Revision 7, as on the desktop.

`corpus.expected` holds one line per check, `<title> <check> <hash>
fw=<fingerprint>`. `--bless` writes it sorted and replaces only the titles
whose scripts completed. An interrupted script retains all its old lines
and makes the command fail, even if earlier checks succeeded. Completed
titles with changed frame hashes can still be blessed deliberately.

## Optional protected disks

[protected.md](protected.md) records the sources and temporary-download recipe
for Captain Goodnight (including its side-B swap), Prince of Persia and
Bandits (real FLUX tracks).
`protected.manifest` and `protected.expected` are separate from the default
corpus: commercial images are neither tracked nor packaged. All swap media
are copied and hash-checked before the title starts, just like initial media.
A missing or mismatched side B skips the whole title, never a partial pass.

## Vendor media

Run the optional tests from the project root. Supply your own unmodified
images and ROMs. The tests use no public BBS. The ProTERM test creates a
temporary copy because the installer writes its settings to disk.

```sh
cmake --build build --target test_vendor_media
./build/tests/test_vendor_media speech "/path/to/Mockingboard Sound-Speech Generator.dsk"
./build/tests/test_vendor_media berzap /path/to/berzap.dsk
./build/tests/test_vendor_media proterm /path/to/PROTERM_V31.po
```

* **Speech** uses `roms/apple2p.rom`, `roms/disk2.rom` and `roms/sc01a.bin`.
  It chooses **C** on the Sound/Speech I disk, samples the phoneme latch
  every frame, measures output energy and checks the menu on return.
  The reference disk has SHA-256
  `5745a87e1c6dfb9948ce9fa759d27504a22883c2ff0349e195c9370bbd6e238c`.
* **Berzap!** uses the same ROMs as Speech. On the Infinity Limited disk
  (SHA-256 `1a9ac07a3cbe9fe12babda667420852d6ab26ddbd74a2e4f5e75e30827fe980c`),
  press Ctrl-C, Right five times, Space and Return to select Mockingboard
  Sound/Speech. Press Space at the title screen. The test checks a sequence
  of nine SC-01A codes in the first room, independently of AY audio.
* **ProTERM** uses `roms/apple2e.rom`, `roms/341-0438-a.bin` and
  `roms/ssc_341-0065-a.bin`. It expects a fresh 800 KiB installation
  (SHA-256 `85681fa755100d4eb5035127ba01d1f37e7ae2bd0e50fc56d308b7618865957c`).
  After installation the test destroys the machine, boots a new one
  from the saved copy and verifies that ProTERM sends the saved Hayes
  initialization string. The guest dials 1, sends HELLO, displays WELCOME
  APPLE II from a local TCP peer and returns offline through Open Apple-H.
  The separate `iwm_underrun_diagnostic` test distinguishes the normal
  end of a Sony GCR field from a truncated write.

## Three-emulator WOZ matrix

Use Python 3.10+ and Pillow. The input is a local directory containing the
disks and the `manifest.json` produced by `tools/woz_corpus_fetch.py`. No
downloads occur during a run. Keep the emulator binaries and ROMs unchanged
until the run completes. Build POM2's libretro target before starting.

```sh
cmake --build build --target pom2_libretro
python3 tools/woz_matrix.py --corpus "$WOZ_DIR" --out build/woz-matrix \
    --pom2 build/pom2_libretro.dylib --roms roms \
    --applewin "$APPLEWIN_CORE" --mame "$MAME" --mame-roms "$MAME_ROMS" \
    --per-profile 50 --jobs 4
python3 tools/woz_report.py build/woz-matrix
python3 tests/corpus/test_woz_report.py
```

The example uses a macOS library filename. Use the corresponding shared
library on other platforms. Supply an AppleWin libretro core with the
Apple II Plus, enhanced IIe and 50 Hz options. POM2 uses
`apple2p.rom`, `apple2_char.rom`, `apple2e.rom`, `apple2e_char.rom`,
`apple2c-16K.rom`, `disk2.rom` and `diskii_p6.rom`. MAME needs the
`apple2p`, `apple2ee`, `apple2c` and `apple2eefr` sets plus their
devices. Use `mame -listroms DRIVER` to check names and checksums. The
IIc set uses the 16 KiB ROM and the enhanced IIe character ROM. The PAL
set uses the French enhanced IIe. Its keyboard ROM is marked BAD_DUMP.

The default sample assigns 50 different disks to each of four profiles.
It takes distinct disk hashes in ascending order, prioritising the II+
and IIc before the two enhanced IIe groups. An unspecified hardware mask
is eligible. The PAL sample measures 50 Hz behaviour on enhanced IIe
software. Disks marked 13-sector only, 3.5-inch or IIgs-only are excluded.
Selection ignores records without a disk hash and compares titles after
removing the collection suffix. A truncated INFO header excludes the disk.
Only known hardware bits count. If none are set, a complete META chunk
can supply the machine list, including an IIgs-only restriction.
The IIc has no AppleWin cell. The 200-title run therefore has 550 boots and
1,650 PNGs. Each worker uses a temporary read-only copy of its disk.

The output directory contains the selected manifest, per-boot JSON and
PNG captures, an interactive local `index.html`, `observations.json` and
`report.md`. The HTML lets you switch time, search titles and review
anomalies. Keep the PNGs beside it. Only publish the disk-free Markdown
table. Times are nominal. A visible screen can still be a menu or loader.
Use the final checkpoint for the score and compare common profiles when
ranking cores. Always inspect the captures behind a discrepancy.

Rerun the same command to resume. `--only pom2` reruns just POM2 if its
binary, firmware, measurement code or cached images changed. Use a fresh
output directory for an independent repeat. Compare with a previous run
using `python3 tools/woz_report.py NEW --baseline OLD/observations.json`.
Changes in the pixel hashes are reported for review. A missing comparison
or a previously visible screen that becomes blank, an error, a boot
banner or a monitor stop produces a nonzero exit. The report also returns
a nonzero exit for incomplete or damaged data without a baseline.
An empty sample or duplicate disk/profile pairs in the baseline are errors.
The report reads results from each boot directory, ignoring stale scores
in the manifest. New runs record PNG dimensions alongside the pixel hash.
Older runs can verify only the pixel bytes.

To check POM2 alone against the [December audit](../../docs/audits/woz-matrix-2026-12-15.md),
use the original manifest and disk set. The reference stores only disk
identifiers, titles, profiles, verdicts and pixel hashes. The report still
shows unmeasured columns as incomplete. Only the selected core affects
the comparison and exit status.

```sh
python3 tools/woz_matrix.py --only pom2 --corpus "$WOZ_DIR" --out build/woz-check \
    --pom2 build/pom2_libretro.dylib --roms roms
python3 tools/woz_report.py build/woz-check --only pom2 \
    --baseline tests/corpus/woz-pom2-2026-12-15.json
```
