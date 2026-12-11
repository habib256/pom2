# Casso peripheral scenarios in POM2

Upstream revision [c57c591](https://github.com/relmer/Casso/tree/c57c591d719f5d9463a9d48afbbc21b29eeecaca). The grades below follow the repository's [evidence conventions](../../CLAUDE.md). A passing guest program establishes what that program observed.

| Scenario | Observation and scope |
|---|---|
| ProFile | Slot 7 on the headless Apple IIe. Select the matching ROM with `POM2_PROFILE5_ROM` or `POM2_PROFILE10_ROM` and mount an image with `--profile5` or `--profile10`. Tests check the Apple ROM digest, boot ProDOS, create a directory and file, and cold-boot to read the file. The ROM driver writes and reads the final physical sector (9727 or 19455), and the host checks all 512 bytes. [C] Apple ROM protocol exercised. [D] Casso's handshake model. The injected readiness delay uses CPU cycles. [F] Physical spin-up, seeks and sector tags. |
| 800 KiB | SuperDrive firmware ejects, then reads a different 512-byte block on a new medium. The UniDisk drive CPU executes its ROM, reports offline after eject, then the Apple reads replacement data from the same unit. The second unit remains independently addressable. [C] Guest and drive firmware. |
| Print Shop | The application produces the pinned 2,097-byte stream. The default RGB page is a POM2 regression. [D] Casso's unmodified ImageWriterInterpreter and PrintRaster consumed the same bytes. Enumerating GetCell(x,y) on native rows 24,26,…,38, columns 0…1279, gives the reference ribbon planes. With auto-feed off, POM2's combined passes match at the same paper height. With the default auto-feed, the yellow, magenta and cyan scans match individually at different heights. [F] Physical paper registration and ink density require a print with recorded switch settings. |
| SSC and Uthernet II | The SSC EPROM services both slot 2 and slot 5. A slot-5 guest also exchanges all 256 byte values with the peer in each direction using the ACIA. Telnet65 sends a checked line, receives a distinct reply and detects peer closure through Uthernet II on loopback. The latter exercises TCP and a real guest application. |
| SCSI Rev C | The existing firmware suite covers degraded boot. Register-driven commands also seed and clear REQUEST SENSE independently for two target IDs. POM2 retains the C800 owner until CFFF. Casso and POM2 differ on eviction by another slot; a physical bus trace would settle that difference. |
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

```sh
ctest --test-dir build --output-on-failure -R '^(wizardry_track_layout|prodos_hello_swap_.*)$'
```

## Rev C in the slot manager

On a machine with expansion slots, choose **Apple II SCSI Card (Rev C)** and apply the slot configuration. Install the 16 KiB Apple EPROM at `roms/341-0437-a.bin`. The two hard disk bays represent SCSI ID 6 and ID 5 in that order. Mount an image in either bay, or eject it from the slot manager. The two disks have independent write protection and write-back settings.

[C, Apple 341-0437-A] The firmware test mounts two images through the card’s media interface, boots one and calls the Apple block driver to write distinct data to block 42 on both. It checks all 512 bytes after reading each file back from the host. A protected write and a read beyond capacity return errors. Tests also resume a partially read REQUEST SENSE response and restore a saved machine with mounted media. These are separate checks from the physical bus experiment.

The [6502 probe and binary](../../tests/fixtures/scsi-window) can run on a slotted Apple II with the Rev C in slot 7 and an SSC in slot 2. Load `window.bin` into free main RAM at $6000, reserve $6100–$613F and call $6000 from the monitor. Dump `6100.613F`. The four rows sample $CC00–$CC0F after selecting slot 7, slot 2, 7 then 2, and 2 then 7. Each trial releases the window by reading $CFFF first. Identical single-card signatures make the experiment inconclusive. In POM2 the first two rows differ and the last two repeat the first two in order. [F, physical Rev C and SSC] The result on hardware is open.

## Diagnostic disks and utility postconditions

* The five [Casso diagnostic disks](https://github.com/relmer/Casso/tree/c57c591/Apple2/Demos) are included under their upstream MIT license in `tests/fixtures/casso-mockingboard`. Each boots in a IIe with a Sound II in slot 4. The tests read AY registers, measure the mean interval between IRQ-driven tone changes (4,098 emulated cycles), check the SSI-263 write sequence and require nonzero finite audio. [D, Casso c57c591] The sequences are program oracles. [F] The analogue waveform and timbre still lack a matching physical recording.
* The SSC Speediboot scenario receives the 280-block ADTPro disk. It compares all 64 screen holes before and after Receive on the IIe. The 63 locations other than $07F8 must retain their values. $07F8 is logged. The received image is compared byte for byte and rebooted.
* `guest_vedrive` runs the distributed ADTPro 2.1.0 VEDRIVE on Uthernet II and inspects ProDOS’s device list and vectors. Slot 6 drives 1 and 2 leave the list, slot 1 drives 1 and 2 appear, and both point to the installed driver. Applesoft saves a program over loopback UDP, clears memory, loads it and executes it. The host independently lists the saved program from the served volume.
* [D, Casso ProFile handshake] The ProFile register test sends $AA instead of $55 in both command and read handshakes. It retries and reads the identification response from each capacity, with four zero status bytes and respectively 9,728 and 19,456 blocks. The test drives card registers directly. The separate ProFile firmware tests boot ProDOS.
