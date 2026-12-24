# Casso peripheral scenarios in POM2

Upstream revision [c57c591](https://github.com/relmer/Casso/tree/c57c591d719f5d9463a9d48afbbc21b29eeecaca). The grades below follow the repository's [evidence conventions](../../CLAUDE.md). A passing guest program establishes what that program observed.

| Scenario | Observation and scope |
|---|---|
| ProFile | Slot 7 on the headless Apple IIe. Select the matching ROM with `POM2_PROFILE5_ROM` or `POM2_PROFILE10_ROM` and mount an image with `--profile5` or `--profile10`. Tests check the Apple ROM digest, boot ProDOS, create a directory and file, and cold-boot to read the file. The ROM driver writes and reads the final physical sector (9727 or 19455), and the host checks all 512 bytes. [C] Apple ROM protocol exercised. [D] Casso's handshake model. The injected readiness delay uses CPU cycles. [F] Physical spin-up, seeks and sector tags. |
| 800 KiB | SuperDrive firmware ejects, then reads a different 512-byte block on a new medium. The UniDisk drive CPU executes its ROM, reports offline after eject, then the Apple reads replacement data from the same unit. The second unit remains independently addressable. [C] Guest and drive firmware. |
| Print Shop | The application produces the pinned 2,097-byte stream. The default RGB page is a POM2 regression. [D] Casso's unmodified ImageWriterInterpreter and PrintRaster consumed the same bytes. Enumerating GetCell(x,y) on native rows 24,26,…,38, columns 0…1279, gives the reference ribbon planes. With auto-feed off, POM2's combined passes match at the same paper height. With the default auto-feed, the yellow, magenta and cyan scans match individually at different heights. [F] Physical paper registration and ink density require a print with recorded switch settings. |
| SSC and Uthernet II | The SSC EPROM services both slot 2 and slot 5. A slot-5 guest also exchanges all 256 byte values with the peer in each direction using the ACIA. Telnet65 sends a checked line, receives a distinct reply and detects peer closure through Uthernet II on loopback. The latter exercises TCP and a real guest application. |
| SCSI Rev C | The existing firmware suite covers degraded boot. Register-driven commands also seed and clear REQUEST SENSE independently for two target IDs. A power-on, a bus reset and a medium change leave a UNIT ATTENTION (ASC $29, $28): the firmware's boot scan takes the first, and a disk changed under a running system gives one $27 to the next ProDOS call. The registers also drive the messages, the absent units, FORMAT UNIT, MODE SELECT and VERIFY. POM2 retains the first owner until its release address is accessed. Apple documents bus contention when software omits the release. The six-row probe below distinguishes that case from a valid handoff. |
| Sirius Joyport | Casso's JoyportTest.dsk displays both jacks and all ten contacts. Complementary masks check open and closed on every contact. Joyport.do times out on the first step, retries only that step and advances after the correct direction arrives. |
| No-Slot Clock | The ProDOS driver reads 7 September 2026 at 21:30. GET_TIME returns 27 35 1E 15 at BF90 and MACHID bit 0 is set on a detected clock. Negative controls check four zero bytes and the bit cleared. II+, original and Enhanced IIe, IIc and IIc Plus are exercised. The II+ driver sees a clock beneath slot 1, and misses one beneath the motherboard ROM. |
| Disk library | Each .pom2-review sidecar records the image hash, reference hash, boot oracle and three verdicts. The library rechecks the image before displaying it. The DOS-order checker covers referenced VTOC, catalog, track/sector lists and data sectors, including ownership conflicts. Raw mode leaves allocation unassessed. WOZ containers are outside this DOS-order check. A reference match establishes equality to the designated image; the original floppy's physical surface requires independent acquisition evidence. |

Generate a library report for a DOS-order image and open **View contents** in the library. For a WOZ, open **Capture verification**. Omitting the digest or boot marker records that the respective check has no reference or was untested.

```sh
python3 tools/review_capture.py disk.dsk --headless build/pom2_headless \
  --filesystem dos-order --boot-text 'DOS VERSION 3.3  SYSTEM MASTER' \
  --reference-sha256 "$SOURCE_SHA256"
```

The archive regression reconstructs the marked-free catalog track on a DOS System Master, checks it again as raw media, and boots the protected [Choplifter WOZ](https://archive.org/details/wozaday_Choplifter). Set `POM2_CHOPLIFTER_WOZ` to the local 00playable.woz. The oracle is the title frame after 20 million IIe cycles. The Joyport programs come from [Casso's diagnostic disks](https://github.com/relmer/Casso/tree/c57c591/Apple2/Demos) and [JoyportTest.dsk](https://github.com/relmer/Casso/blob/c57c591/Disks/Casso/JoyportTest.dsk). Set `POM2_JOYPORT_READOUT` and `POM2_JOYPORT_DIAGNOSTIC` to JoyportTest.dsk and Joyport.do respectively. Tests validate their digests.

## Wizardry I track alignment and ProDOS removable volumes

Set `POM2_WIZARDRY_WOZ` to the [22-JAN-82 v2.1 boot disk](https://archive.org/details/wozaday_Wizardry) (`00playable.woz`). On an enhanced IIe, `wizardry_track_layout` locates sector zero in each circular bitstream and reconstructs the measured angular positions. The control aligns sector zero on tracks 10 through 14. Both WOZ files decode to all 560 original 256-byte sectors, including their GCR checksums. Both execute the return at $8B74 from Wizardry’s sector-zero measurement. With the original angles, a space at 30 emulated seconds brings up the versioned Start Game menu. The control reaches BRK at $007E and misses the menu. This controls angular layout while retaining each track’s original bits and gaps. Casso also experiments with synthesizing tracks from a sector image and measuring a physical drive. Those are distinct experiments. [Upstream scenario and provenance](https://github.com/relmer/Casso/blob/c57c591/ScenarioTests/CassoLinkHardwareTests.cpp#L1154)

The three `prodos_hello_swap_*` cases boot ProDOS from a generated 1,600-block FIRST volume, issue OPEN, GET_EOF, READ and CLOSE on /FIRST/HELLO (1,500 bytes), and send SmartPort CONTROL/EJECT. In the same running guest, they open /LATER/HELLO (2,500 bytes) on the replacement disk. The host checks both reads against independently generated payloads and extracts the second file from its image for a full comparison. The configurations are IIe/SuperDrive, IIe/Liron and IIc Plus/internal Sony. On Liron, a downloaded routine must also return $6D from the drive processor through the real UniDisk ROM. The UniDisk block transport uses POM2’s SmartPort responder. These are firmware and guest-software observations. Physical timing remains unmeasured.

On 2026-12-14, the original A2R 2 boot and scenario sides from the same
archive converted to WOZ, booted on an enhanced IIe, and reached the
castle. The Training Grounds saved a new fighter on the converted scenario
disk. The roster found the fighter after a cold boot and remount. The
separate **Make New Scenario Diskette** utility first failed after seven
tracks. Track 7 sector 9 had a damaged data field at track center and a
valid field at the same indexed angle on track 7.25. With that field
recovered, the utility copied nine tracks and then failed on track 9.
Sector 7 there lacks a recognizable closing mark in the centered captures.
The archive's solved scenario WOZ copied all 35 tracks to the same kind
of destination. [Original and solved captures](https://archive.org/details/wozaday_Wizardry)

```sh
ctest --test-dir build --output-on-failure -R '^(wizardry_track_layout|prodos_hello_swap_.*)$'
```

## Rev C in the slot manager

On a machine with expansion slots, choose **Apple II SCSI Card (Rev C)** and apply the slot configuration. Install the 16 KiB Apple EPROM at `roms/341-0437-a.bin`. The two hard disk bays represent SCSI ID 6 and ID 5 in that order. Mount an image in either bay, or eject it from the slot manager. The two disks have independent write protection and write-back settings.

[C, Apple 341-0437-A] The firmware test mounts two images through the card’s media interface, boots one and calls the Apple block driver to write distinct data to block 42 on both. It checks all 512 bytes after reading each file back from the host. A protected write and a read beyond capacity return errors. Tests also resume a partially read REQUEST SENSE response and restore a saved machine with mounted media. These are separate checks from the physical bus experiment.

[B, Apple Developer Technical Support] A card can keep driving the expansion bus while another enables its ROM. Apple documents this conflict for the SSC and UniDisk controller and prescribes accessing $CFFF before entering the next card. The same note identifies $07F8 as MSLOT, the slot bookkeeping byte used during interrupts. This explains why the Speediboot test reports that byte separately. [Apple II Miscellaneous Technical Note #3](https://mirrors.apple2.org.za/apple.cabi.net/FAQs.and.INFO/A2.TECH.NOTES.ETC/A2.CLASSIC.TNTS/a2misc003.htm)

The [6502 regression](../../tests/fixtures/scsi-window) samples $CC00–$CC0F with a Rev C in slot 7 and an SSC in slot 2. The probe writes $00 to $C0FA to select Rev C EPROM bank 0 and leaves that bank selected. [C, Apple ROMs] At $6100 and $6110 it stores each card’s individual signature. The host compares every byte with the Rev C bank 0 image and the signature at offset $400 in SSC EPROM 341-0065-A. The two signatures disagree in 68 of 128 bit positions. Rows $6140 and $6150 release via $CFFF between selections and reproduce the incoming card’s signature in both orders. Rows $6120 and $6130 omit the release and record POM2’s deterministic first-owner policy. [F] The individual data bits under contention for this particular pair have no measured reference.

The Rev C slot page now follows BANK_SEL bit 3: ROM address line A13 is not gated by IOSEL. [B, Jerzy Sobola’s schematic of the card, 2005, traced from a real card, image read] EA13 comes straight from the bank latch (74LS273 U3E, D3); GG Labs and the gorlik disassembly report the same. [C, Apple 341-0437-A] Apple’s ROM duplicates the slot page in banks 0 and 8, all but the last four bytes. The regression uses a differently marked image to distinguish the two and exercises all 256 bank-register values. [Rev C reverse engineering](https://gglabs.us/node/2071) and [bank map and ROM disassembly](https://github.com/gorlik/a2scsi-rom#useful-info)

## Diagnostic disks and utility postconditions

* The five [Casso diagnostic disks](https://github.com/relmer/Casso/tree/c57c591/Apple2/Demos) are included under their upstream MIT license in `tests/fixtures/casso-mockingboard`. Each boots in a IIe with a Sound II in slot 4. The tests read AY registers, measure the mean interval between IRQ-driven tone changes (4,098 emulated cycles), check the SSI-263 write sequence and require nonzero finite audio. [D, Casso c57c591] The sequences are program oracles. [F] The analogue waveform and timbre still lack a matching physical recording.
* The SSC Speediboot scenario receives the 280-block ADTPro disk. It compares all 64 screen holes before and after Receive on the IIe. The 63 locations other than $07F8 must retain their values. $07F8 is logged. The received image is compared byte for byte and rebooted.
* `guest_vedrive` runs the distributed ADTPro 2.1.0 VEDRIVE on Uthernet II and inspects ProDOS’s device list and vectors. Slot 6 drives 1 and 2 leave the list, slot 1 drives 1 and 2 appear, and both point to the installed driver. Applesoft saves a program over loopback UDP, clears memory, loads it and executes it. The host independently lists the saved program from the served volume.
* [B, ProFile Communication Protocol pp. 2-5, page images read] The ProFile register test sends $AA instead of $55 in the command and the read handshakes. After each the drive offers its four status bytes with the NAK bit (status byte 1 bit 7) set, then is back at $01, "get a command"; the next accepted command clears the bit [C, 341-0080-B]; Casso c57c591 kept offering the refused state instead, as POM2 did until 2026-12-22 (an owner decision). The test then reads the spare table of each capacity (9,728 and 19,456 blocks, 32 spare sectors, the FF FF FF delimiters), writes with $01 (answered $03), $02 (answered $04) and $03 (answered $05), and reads and writes past the end (status byte 3 bit 6, block number invalid). The test drives card registers directly. The separate ProFile firmware tests boot ProDOS.


## SSI-263 phrase recordings

[A, Tom Charlesworth’s physical SSI-263 recordings] Two published mono recordings play seven phrases in the same order at RATE $B and $C. The optional regression boots the v0.7 disk on a POM2 IIe with a Sound II in slot 4, selects the recorded-phoneme voice, and plays keys A through G at both settings. It checks SHA-256 for the disk and both recordings. [Recording links and phrase list](https://github.com/tomcw/play-sc01-using-ssi263/blob/11025ed20d9f05afe899c854db43a85ba8a850c4/README.md#examples) · [Hardware provenance](https://groups.google.com/g/comp.sys.apple2.programmer/c/F3JfFVOR6pc) · [v0.7 disk](https://github.com/tomcw/play-sc01-using-ssi263/releases/tag/v0.7)

The earlier full-band RMS measurement counted a slow baseline shift at the end of “Ouch!” as part of the phrase. At RATE $B this gave 490 ms on the recording. The regression now sends both the captured guest PCM and the hardware recording through the same two-pole 80 Hz high-pass filter. In 10 ms windows, a gap longer than 250 ms below −35 dBFS separates the seven manual keypresses. The first and last windows above 10% of each phrase’s peak RMS define its span.

| “Ouch!” | Recorded hardware | POM2 recorded voice | Difference |
|---|---:|---:|---:|
| RATE $B | 360 ms | 320 ms | 40 ms |
| RATE $C | 290 ms | 260 ms | 30 ms |

As a sensitivity check, moving the cutoff from 60 to 120 Hz gave 350–360 ms on the hardware recording and 320 ms on POM2 at RATE $B. The disk translates “Ouch!” into four consecutive non-pause phonemes ($10, $14, $28, $32), each with DUR=0. At POM2’s 1.022727 MHz XCK, their combined programmed durations are 320.4 ms at $B and 256.3 ms at $C. Those are digital timer intervals. The remaining difference in acoustic endpoints includes the response of the voice and recording chain. [Guest phrase](https://github.com/tomcw/play-sc01-using-ssi263/blob/d877dd2/chip-sc01.a) · [Guest translation table](https://github.com/tomcw/play-sc01-using-ssi263/blob/d877dd2/chip-ssi263.a) · [B, SSI 263A data sheet, time base](http://www.visual6502.org/images/263P/SSI_263A_Data_Sheet.pdf)

Across all fourteen comparisons the largest absolute difference was 50 ms. The regression allows 60 ms (one extra analysis window), requires every phrase to shorten at RATE $C and checks its C/B ratio within five percentage points of the recording. These bounds describe this disk, voice and measurement. For “Ouch!”, the test also measures spectral balance in the first and last thirds of each source’s active span. It divides energy in the 2–8 kHz band by energy in the 300 Hz–2 kHz band, using second-order high-pass and low-pass filters for each band. This ratio cancels overall gain. A 3 dB regression tolerance covers the observed differences at both rates.

| RATE | Opening, hardware / POM2 | Closing, hardware / POM2 |
|---|---:|---:|
| $B | −12.2 / −13.4 dB | +5.7 / +4.1 dB |
| $C | −12.8 / −13.2 dB | +5.9 / +4.0 dB |

[A, published recordings] The closing third contains proportionally more high-frequency energy at both rates. POM2 reproduces the rise, with 1.6–1.9 dB less relative high-frequency energy in the closing third. The recording chain contributes to the measured balance. For the six other phrases the regression integrates both bands over the whole active span. The largest difference was about 2.4 dB (“Game over”, RATE $B). This describes broad spectral balance over a phrase.

[A, same two physical recordings] The initial vowel in “Ouch!” measures 70.8 Hz at both rates. The guest holds inflection constant. The chip model with its verified parameter ROM gives 71.4 Hz, the recorded-phoneme voice 90.9 Hz. The estimator takes 40 ms starting 15 ms after detected onset, band-limits to 150–1500 Hz and maximizes normalized autocorrelation at 8 kHz. The physical and chip-model peaks are one lag sample apart (113 versus 112). The optional native regression allows 2 Hz. This tests one vowel at one inflection. The recorded voice uses fixed-pitch samples.

An exploratory formant estimate used the same interval resampled to 8 kHz, pre-emphasis 0.97, a Hamming window and autocorrelation LPC. Varying the order from 8 to 12 gave two low resonances near 760–792 and 1125–1192 Hz on the physical captures (positive-frequency poles above 200 Hz, bandwidth below 600 Hz, orders 8, 10 and 12). On the native voice, order 12 resolved an extra pole between the first two peaks reported by order 8. This single interval does not establish a reliable correction to the chip model’s filter.

The ROM importer accepts the [pinned Appletini readmemh table](https://raw.githubusercontent.com/hasseily/appletini-one/d225b7512e7b1fdf7162a1d90a55e4ef2927ad9d/hdl/apple/ssi263_sc02_rom.mem) directly or as a ZIP member. It reconstructs the 2048-byte image from the 512 active bytes and zero padding, then checks the catalog SHA-256. With the voice set to Automatic, importing the table makes the native voice available.

### D7 during a pending phoneme

[A, reported measurement on two SSI 263 APs] Appletini recorded D7 at roughly 10 ms intervals. A PA write at tick 840 cleared D7. Another R0 write at 850 arrived with D7 still low. The first high samples were at 853 and 854. Restarting a full 131072-clock period predicted tick 863. POM2 now retains the pending response deadline for a different phone at unchanged effective duration within a uniform-rate period. The phone and its audio cursor still change on the write. The smoke regression checks the 30–40 ms observation window and checks that writing after D7 rises starts a full period. The capture leaves the internal latch design and mixed-rate or changed-duration writes unresolved. [Capture report and log provenance](https://github.com/hasseily/appletini-one/blob/c2dc67d5ba941ec2d67b2390c98d5c371ea7cf25/docs/SSI263_CAPTURE_COMPARISON.md#first-findings)

Put the disk and the two linked MP4s in one directory as `play-sc01-using-ssi263.dsk`, `ssi-B.mp4` and `ssi-C.mp4`. Install FFmpeg and run:

```sh
cmake -S . -B build -DPOM2_SSI263_RECORDINGS=/path/to/files
cmake --build build --target card_scenario_machine
ctest --test-dir build -V -R '^ssi263_recorded_phrase_rates$'

# Also compare the native voice pitch when the parameter ROM is available.
cmake -S . -B build -DPOM2_SSI263_PARAMETER_ROM=/path/to/ssi263.bin
ctest --test-dir build -V -R '^ssi263_native_recording_pitch$'
```
