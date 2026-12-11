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
