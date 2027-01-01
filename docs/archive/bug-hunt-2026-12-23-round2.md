# Bug hunt — 2026-12-23, second round

Ten more passes the same day, at `b6390c07`: two against the first round's own
changes, one with hostile files, one on failures, four against primary
documents, one on the user documentation and one on tests, CI and licences.
Same method as [the first round](bug-hunt-2026-12-23.md): read and probe
first, fix after a second reading of the code. What changed is in the
[CHANGELOG](../../CHANGELOG.md) entry of 2026-12-23, "Ten more adversarial
passes".

Two findings could cost a user data: on a Mac, a settings file read half-way
was taken for the whole file and saved back over it, and two disk tools
started together on one image lost one of the two files. One was a security
hole of the same day, in the proxy rule for disk links, closed before any
release.

## Passes

| Pass | Slice | Result |
|---|---|---|
| 1 | The first round's storage changes | 3 defects fixed, 1 declined; none corrupts the file on disk. |
| 2 | Its other changes, and the proxy rule | The proxy rule's local-host fence could be passed by an odd spelling; about 8 smaller points. |
| 3 | Hostile and damaged files | 5 small defects. Over a million mutated files, most under ASan/UBSan: no new memory error in POM2's own code. |
| 4 | Failed reads, refused threads, two programs on one file | 6 defects, the two data losses among them. |
| 5 | Processor, memory, video, mouse, clock against sources | 5 defects, about 25 texts. |
| 6 | Sound, serial, printers against sources | 1 defect fixed, 1 left to the owner, 1 found in the Z8530 and left in TODO; 11 texts. |
| 7 | Disks and formats against sources | 7 defects, about 14 texts. |
| 8 | Network and servers | 6 defects, 4 texts. |
| 9 | User documentation against the program | 3 defects, 10 texts. |
| 10 | Tests, CI, licences | 2 vendored decoders patched, a release job that would have failed, guards widened. |

## Read against the source this time

- **As page images:** Synertek SY6551 (1981-1982 Data Catalog), Videx
  Videoterm schematic V8010, NEC uPD1990AC (1983 data book), Eve and Video-7
  manuals (the pages cited), ProFile Communication Protocol, Epson FX manual
  vol. 2 App. D, AppleMouse II User's Manual p. 47, Apple's SSC manual p. 24.
- **As text or OCR**, which the citations say: SSI 263A sheet, Synertek
  SY6522, VGM 1.71, WOZ 2.1, MOOF, A2R 2 and 3, ATA-2 rev 4c, SanDisk CF OEM
  manual rev 12.0, IWM spec rev 19, NCR SP-1051, Apple IIgs Firmware Reference
  ch. 7, Apple IIc Technical Reference Manual App. E, RFC 1952, Adobe BDF 2.2,
  the YM and LHA format notes, Microsoft, Amazon and Scaleway's pages on their
  cloud addresses, NVD on the audio decoders.
- **As disassembly:** the ProFile's Z8 firmware (341-0080-B, 10 MB 3.99 and
  4.04), the mouse card's 341-0269, the SCSI card's 341-0437-A.
- **Not reached:** bitsavers.org and the sites that refuse automated clients,
  SCSI-1 (X3.131-1986), UniDisk 3.5 Technical Note #4, the RX-80's own manual.

## Declined

- A host folder reached through a link to another volume, with both the image
  and its copy deleted: too rare for a fourth change of that rule.
- The FLUX converters' seam (one drops, one wraps a transition in the last
  half cell): 240 rotated tracks decoded the same.
- The //c mouse moves twice as far as the real one: a host convenience, kept
  and now documented ([B] IIc Technical Note #1).

## Not verified

- Nothing was checked on a real card. The proxy rules were not run on Windows,
  nor through a real corporate proxy, nor with a curl older than 8.7.
- No window was opened for the Browse filters and folder lists.
- No test covers the ROM download, the LaserWriter and the Hayes modem when
  the system refuses a thread, nor the CoreMIDI fix.
- The AppleSingle, BinSCII and BASIC readers got little from the fuzzing: they
  rest on reading.

## Open

In [TODO](../../TODO.md): the DCD/DSR interrupt of the 6551, where the makers
disagree and the owner chooses; the Z8530's character lost on a register
change; the end of a Windows session; miniaudio 0.11.26; the SCSI-1 gaps; the
ADTPro Server's nibble repeat.
