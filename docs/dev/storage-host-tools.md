# Host disk tools: `pom2_disk`, `pom2_prodos`, `pom2_dos33`, `pom2_cpm`, headless test runs

What the command-line disk tools guarantee, which library owns which job, and
how `pom2_headless` runs a program as a test.

Files: `src/pom2_disk.cpp`, `src/pom2_prodos.cpp`, `src/pom2_dos33.cpp`, `src/pom2_cpm.cpp`, `src/HostToolFiles.h`, `src/ReadWholeFile.h`, `src/DiskBuilder.*`, `src/ProDOSDiskFs.*`, `src/ProDOSImageFile.*`, `src/Dos33DiskFs.*`, `src/CpmDiskFs.*`, `src/ApplesoftTokenizer.*`, `src/AppleSingle.*`, `src/HostFileImport.*`, `src/WozRecover.*`, `src/WozCompat.h`, `src/diskcommander/DiskCatalog.*`, `src/pom2_headless.cpp`, `src/TestPortCard.*`, `tools/testport/`

`pom2_dos33`, `pom2_prodos` and `pom2_cpm` work **inside** a disk (files).
`pom2_disk` works on the disk **itself** (make, inspect, repair) and reads any
catalog without changing it (`inspect`, `compare`, `extract`, over
`DiskCatalog`). Each `main()` is a few hundred lines over a library tested
without it; `disk_tools_smoke` (a CMake script, so it runs on Windows)
exercises all four tools.

| Library | What it owns | Test |
|---|---|---|
| `DiskBuilder.*` | a formatted empty DOS 3.3 disk; the "not a startup disk" boot sector; the direct-boot disk; DOS ↔ ProDOS sector order | `disk_builder`, `disk_builder_boot` |
| `ProDOSDiskFs.*` | a ProDOS volume edited in place: format, list, read, write, remove, mkdir | `prodos_disk_fs` |
| `ProDOSImageFile.*` | the FILE around the volume: `.po`/`.hdv` blocks, 140 KB `.dsk`/`.do` DOS order, `.2mg` by its magic (ProDOS or DOS order; header and chunks kept byte for byte, data from byte 52 on; the lock bit refuses writes; nibble 2IMG refused) | `prodos_image_file` |
| `Dos33DiskFs.*` | the files of a DOS 3.3 disk | `dos33_disk_fs` |
| `ApplesoftTokenizer.*` | a text listing → the program as Applesoft stores it | `applesoft_tokenizer` |
| `AppleSingle.*` | the wrapper cc65, CiderPress and Cadius use to carry a type; a wrapper with a resource fork is refused on `put` unless `--data-fork-only` says to drop it | `apple_single`, `host_file_import` |
| `HostFileImport.*` | what a host file becomes on an Apple volume (one decision for every `put`) | `host_file_import` |
| `WozRecover.*` | a damaged WOZ made healthy, and the report of what it lost | `woz_recover` |
| `WozCompat.h` | what a WOZ says of the machine it is for | `woz_compat` |

## The user's files (`HostToolFiles.h`)

- `pom2_disk new`, `boot` and `recover` publish with an **exclusive**
  filesystem operation unless `--force` is set: another process can take the
  destination while the temporary image is written. Exclusive publication also
  preserves dangling symlinks.
- In the file tools, `get` and `list` (where available) compare output and
  source by filesystem identity before opening the output, which catches
  alternate spellings of, and links to, the disk.
- `put`, `rm`, `mkdir` hold the image's `MediaCommitLock` from before the disk
  is read until exit, so two tools, or a tool and a POM2 committing the same
  file, take turns; without it both read the same disk and one file is lost
  with exit 0. The wait is bounded (10 s). It does **not** make a running POM2
  re-read the image: a disk in a drive is still the drive's (`MediaFileStamp`,
  [external change](storage-external-change.md)).
- `get` and `list` write a new file beside the output and rename it, so a full
  disk leaves the old file whole. A pipe or `/dev/stdout` (redirected to a file
  or not) is written directly, and so is a file in a folder that takes no new
  file.

### A file is read whole or not at all (`ReadWholeFile.h`)

With libc++ (macOS, the browser) a read that fails half-way ends an
`std::ifstream` as the end of the file does, `bad()` false; only C stdio's
`ferror` tells. **Never write `if (f.bad())` after a read loop as the guard.**
Whatever is stored, saved back, hashed or run is read through `readWholeFile` /
`readFilePieces`: tool inputs, the settings, the print history's index, the
rescue notices, `--load`, the TNFS cache stamp, the browser session marker, the
corpus runner, the SDK's file hash, `pom2_adt unwav`, and the libretro core's
disks, playlists, archives and programs. Pinned by `read_whole_file`.

## New disks carry no Apple code

POM2 ships DOS and ProDOS on disks of their own (`packaging/disks/`), so a
"new" disk is a *data* disk. Its boot sector is 38 bytes of our own code that
print `NOT A STARTUP DISK` through the Monitor and drop to the `*` prompt: the
alternative is the PROM jumping into zeros.

- A blank DOS 3.3 disk has **528** free sectors, not the 496 of a DOS-INITed
  one: tracks 1-2 hold no DOS image and are free ([B] Beneath Apple DOS ch. 8,
  `B244`/`B272`: the allocator walks down to track 0 and turns back there).
- VTOC `$30` is `$11`, as DOS's own INIT writes it ([B] ch. 8 `AE8E`); Casso
  writes 18.

## Where a DOS 3.3 catalog ends (`Dos33DiskFs`)

The first entry never used ends it, as in DOS: [C] System Master 680-0210-A,
`$ADD4` (CATALOG) and `$B1EE` (open): `LDA $B4C6,X / BEQ` leaves, `BMI` skips a
deleted entry. Files behind that mark are neither listed nor opened, their
sectors are never given to another file, and reading changes nothing in the
image. Pinned by `dos33_disk_fs`.

## Direct boot: a binary with no operating system

Track 0 sector 0 is a 128-byte loader; the payload follows from track 1, one
sector per memory page. Window `$0900-$BFFF` (page `$08` is the loader's,
`$0300` the PROM's decode table).

The loader contains no sector reader. It re-enters the boot PROM's (`$Cs5C`,
through `($3E)`), one sector per call, by setting `$26/$27` (buffer), `$3D`
(sector), `$41` (track) and the terminating count at `$0800`, as every
operating system on this machine does, and steps the head itself. One sector
per call lets it choose the ORDER: every second physical sector, so a track
costs two revolutions instead of sixteen.

- [D] The loader's bytes and the interleave are Casso's `DirectBootBuilder.cpp`
  @ 2d899adf (MIT), kept verbatim and re-assembled independently; the builder
  is POM2's.
- [C] Its entry points were checked in Apple's `disk2.rom`, the //c's bank 0
  and POM2's own `DiskIIBootRom.h`. The three end their recalibration
  differently (magnet 0 left on, or off); the loader does not care.
- [F] "Interleave 2 is fastest" is Casso's measurement on Casso. It changes
  speed, never the result.
- **`disk_builder_boot` is the proof**: every built disk boots in the real
  machine (POM2's 6502, Memory, Disk II card and drive model), under both
  PROMs, as `.dsk`, `.po` and `.woz`, from slots 6 and 5, with a three-track
  payload (so the loader's own stepping runs) and a load address that is not
  page-aligned and is entered three bytes in. The harness lets the Autostart
  ROM find the card: jumping straight to `$Cs00` skips the ROM's reset, and the
  Monitor then prints through whatever INVFLG the RAM came up with.

## `pom2_prodos` edits in place

`ProDOSVolume.h` builds a volume from a folder and decodes one back; neither
changes one file and leaves every other block alone, which a disk carrying a
boot block or an installed system needs. Every mutator of `ProDOSDiskFs` is
all-or-nothing (a refused change leaves the image byte-identical) and checks
the whole volume first: an inconsistent structure refuses the write. The
Technical Reference's § B.3.1 worked example is reproduced block for block. Its
second opinion is POM2's *other* ProDOS code, in both directions.

- New files get access `$E3` ([B] TRM § 4.4.1 CREATE, "full access permitted";
  the same section also says "usually … $C3").
- Directory headers get `$C3`: [C] for a subdirectory, ProDOS 8's own CREATE
  writes `$C3` there whatever the entry's access (2.0.3 source, XDOS.F `pass`;
  the same bytes in ProDOS 2.4.3); [C] for a volume header, Apple II DeskTop's
  formatter writes `$C3` (`ovl_format_erase.s`). Images also show `$E3`, and
  Apple's System Utilities default is not verified.
- Extended files (`$5`) and a Pascal area (`$4`) are followed from ProDOS 8
  TN #25, the Pascal area as the contiguous run "PPM creates … contiguously
  down from the end" ([B]).
- `verify` also refuses writes to a volume whose Pascal area does not end on
  the last block, carries no `PPM` header (TN #25's VDIR[0]) or lists a
  pseudo-volume outside its own blocks. [C] The one PPM-written volume found
  (Willi Kusche's `PPMEXAMP.ZIP` on Asimov, `PDUCSD12.PO`: an area PPM grew to
  1122 blocks, four 280-block pseudo-volumes from key + 2 to block 65534 of
  65535) has that shape, and POM2 writes around it. [F] An area after a PPM
  contract or Krunch is unseen.
- A volume holding an entry of any other storage type refuses all writes:
  which blocks such an entry owns is in no document.

## The tokenizer follows the ROM, not Casso

PARSE (`$D559`) was disassembled from the local dumps and the rules taken from
it ([C]); Casso differs on eight of them:

- Blanks are dropped outside strings, REM and DATA, and between the letters of
  a keyword.
- The table is tried in order, first match wins; `?` is PRINT.
- `AT` is refused only when the very next character is `N` or `O` (so
  `IF A THEN` really is stored `IF AT HEN`, as the machine does).
- The //e folds case.
- A bare line number deletes that line and a repeated one replaces it,
  silently, as typing them would.
- A stored line body is at most 238 bytes (INLIN cuts a typed line at 239).

It reuses `ApplesoftListing`'s token table, so the two cannot drift, and
tokenize → list → tokenize is byte-identical. In a quoted string, a DATA item
or a REM comment the exported listing preserves the ASCII DEL byte (`$7F`), so
importing it restores the original byte.

Programs modified directly in RAM may contain raw lowercase letters,
operators, `?`, spaces or tabs outside literal text. The listing reports
bytes the tokenizer would fold, turn into tokens or discard. **Save BASIC
listing** in the desktop app only selects Applesoft if the walk reaches
the final zero link inside the range from TXTTAB to VARTAB. Otherwise it
tries the Integer BASIC range from PP to HIMEM. Integer BASIC listing
stops before a record missing its final `$01`. The `document_boundaries`
test covers both dialects.

## `put` decides the type once (`HostFileImport.h`)

An AppleSingle wrapper states the type and wins over the name; else the name
does (`HostFileTag.h`); an Applesoft file that is a typed listing is tokenized
at the address its tag names. An untagged `GAME.bin` is BIN with aux `$0000`,
not a guessed `$2000`: that is the pair `get` writes under that name, and
guessing would relocate a file across a round trip.

## WOZ recovery repairs the container, never the content

Nothing is moved, re-encoded or re-timed, and the damaged file is never the
output.

- A track whose record is usable keeps its bits. A track whose bits are gone is
  unmapped (TMAP `$FF`): a mapped-but-missing track reads as something worse
  than a blank one.
- A file cut short is padded back; a broken chunk chain falls back on the fixed
  positions the reference guarantees; the CRC is recomputed.
- Each track's bit stream is then read as the drive would and every standard
  sector's two checksums are verified. "Does not verify" is not "is damaged":
  a protected track is non-standard on purpose, and the report says "no
  standard sector".
- [F] Flux tracks are carried over untouched and not analysed.

## `pom2_headless` as a test runner

| Option | Effect |
|---|---|
| `--until ADDR` | arms the run-control debugger |
| `--cycles N` | cuts the last frame slice to the budget |
| `--registers` | prints one line |
| `--load [addr:]file` | waits for the ROM to reach KEYIN `$FD1B`, writes RAM below `$C000`, jumps to `--run` or the first load. An AppleSingle names its own address (cc65's apple2 output) |
| `--test-port N` | plugs the paravirtual test port (ARCH-017, `TestPortCard`) in slot N |

`--load` waits for KEYIN because Applesoft's cold start and any disk boot would
overwrite a program loaded at reset.

| Exit | Meaning |
|---|---|
| 2 | test-port assert failed |
| 3 | flat screen; checked only on an unscripted run, since a program stopped at an address need not have drawn anything |
| 4 | the budget ran out before the address, before a `--load` program was launched, or (test port) before the program exited |
| 5 | KIL/STP |
| other | with the test port, the program's own status |

Test-port registers, write-only; reads are the floating bus, so a machine
without the card reads what it always did:

| Address | Write |
|---|---|
| `$C0n0` | a log character (CR/LF ends the line, stdout) |
| `$C0n1` | exit status |
| `$C0n2` | assert (0 = fail, exit 2) |

A card named by `--test-port`/`--mockingboard` takes slot 4 from the default
clock. cc65/ca65 headers are in `tools/testport/`.

## ProDOSDiskFs: evidence for the Pascal area layout
Source: src/ProDOSDiskFs.cpp (ProDOSDisk::fileBlocks, storage type $4)

Which blocks a Pascal area (storage type `$4`) owns, and why `verify` refuses
an area of any other shape.

- [B] ProDOS 8 TN #25: key_pointer is the first block of the area
  (TOTAL_BLOCKS - 2 as created), blocks_used is 2, and "when PPM expands or
  contracts the Pascal area, blocks_used and key_pointer are updated
  accordingly".
- [B] The same note (Apple II Technical Notes, March 1993 CD,
  `docs/Apple 2 Tech Notes 1993 03.pdf` p. 674-675): "As ProDOS stores files
  non-contiguously up from the bottom, PPM creates pseudo-volumes contiguously
  down from the end of the ProFile" — so the area is the contiguous run
  key .. key + blocks_used - 1.
- [B] Apple II Pascal ProFile Manager Manual (archive.org a2ppfmm), p. 18
  Figure 2-2 and p. 19 (page images read): "ProDOS uses file space at one end
  of the ProFile, and Pascal uses space at the other end"; a new pseudo-volume
  is made by "moving the volume directory into the unused space" (down).
- [C] An area PPM EXPANDED still ends at TOTAL_BLOCKS - 1: Willi Kusche's
  PPMEXAMP.ZIP (Asimov, images/programming/pascal/, 2016), member PDUCSD12.PO
  (sha256 a8630521…26f2bf), whose PASCAL.AREA PPM grew to four 280-block
  pseudo-volumes: key 64413, blocks_used 1122, last block 65534 of 65535; the
  header at key reads PSEUDO_DEVICE_LENGTH 1122, CUR_NUM_VOLS 4, "PPM", and the
  four volumes run back to back from key + 2 to the last block.
- [B] TN #25: VDIR[0] is that header, "PPM" its "special validity check", and
  each REGULAR entry holds START "and LENGTH" (the prose; the image shows
  8-byte entries, LENGTH the second word).

So `verify` refuses an area that does not end on the last block, carries no
"PPM" header, or lists a pseudo-volume outside its own blocks: ProDOS could
hand those blocks to a new file.

[F] Still unseen: an area after a PPM contract or Krunch (the end is presumed
to stay put — TN #25 updates key_pointer and blocks_used together). Settled by:
such an image, or PPM's code. A refusal leaves the image byte-identical;
reading is never refused.
