# Bug hunt of 2026-12-30, fourth round

Ten passes over the code left by the [third round](bug-hunt-2026-12-30-round3.md), its corrected
open points included. Every defect below was checked in the code before it was changed.

## Defects corrected

| Where | What was wrong | Source | Pinned by |
|---|---|---|---|
| CFFA | What its S)AVE menu writes was lost at every slot change, profile switch or quit | [B] CFFA Manual 2.11 pp. 14, 34 | `storage_restore_missing_path` |
| No-Slot Clock | Register 0 always read 00; it counts hundredths | [B] SMT manual pp. 28-29, Dallas DS1215 Fig. 5 | `no_slot_clock` |
| `$C800` | Two cards selected at once: the first one won; a real II+ shows the same card in either order | [A] by report, MAME PR 15619, ten pairs | `c800_release` |
| 65C02 | `BRA` made none of a taken branch's dropped reads; the extra decimal cycle made none | [B] Sather IIe Tables 4.3, 4.4; [A] R65C02P2 captures | `m6502_undoc_access_timing` |
| 65C02 with WAI (SDK) | An NMI in the last idle cycle ran one instruction before its handler | Inferred | `m6502_nmi_timing` |
| Speaker, II to //e | A tone of narrow pulses was 19 to 32 dB down in one polarity of two | Computed from [B] Apple's drawing, not measured | `speaker_smoke` |
| MusicSystem | Silent at a host pacing of x12 to x16 | Reproduced | `mountain_musicsystem` |
| FujiNet `N:` | Content-Length was ignored: a cut page passed for whole, and one on a line kept open for a timeout | [B] RFC 9112 §§ 6.3, 8 | `fujinet_net_device` |
| FujiNet `N:` | A timeout gave 144, not 138; five HTTP codes gave the wrong byte | [C] fujinet-firmware @ a42569f | `fujinet_net_device` |
| Uthernet II | A peer's reset met while receiving raised no interrupt bit | [B] W5100S p. 43, inferred for the W5100 | `w5100_socket_seam` |
| NEC, 8510A, DMP, ImageWriter I | Loading a vertical format did not set the top of form | [A] the NEC's own printout; [B] ImageWriter manual p. 90; [F] 8510A, DMP | `imagewriter_escape` |
| 8510A, NEC | They obeyed ImageWriter commands they do not have | [B] both manuals' command lists | `imagewriter_escape` |
| 8510A | DEL took a cell; a faulty tab list kept its tabs | [B] its manual pp. 43, 49 | `imagewriter_escape` |
| Hayes modem | `M`, `L`, `C`, `F`, `T`, `P`, `H1` and a bare `X` answered ERROR and stopped the line; `A/` did nothing; commands after `Z` ran; `ATS7` alone was refused | [B] Smartmodem 300 Hardware Reference (text) | `ssc_keyboard_bridge` |
| ProDOS | A new directory did not date those above it; replacing a file lost its lower-case bits | [C] ProDOS 8 `XDOS.B`, `XDOS.E` | `prodos_disk_fs` |
| //c, empty drive 2 (this day's change, never released) | The IWM's new write handshake kept "in a write" with no disk to take the byte: the machine did not boot | [B] IWM specification pp. 3, 9; [C] the ROM, `$C9B2` | `iicplus_rom_blockwrite`, `zip_chip_iic_boot` |
| //c family's 5.25" write (idem) | After an underrun a WOZ went on being erased until Q7 fell | [B] the same, pp. 3, 7 | `iicplus_rom_blockwrite` |
| No-Slot Clock, ThunderClock (idem) | A clock set by a program moved by the host's time zone when an input recording started or stopped | Reproduced | `no_slot_clock` |
| Disk Commander | A rename, an edit or a move did not date the ProDOS directories above | [C] the same source | `prodos_disk_fs` |
| S.A.M. | A stream of writes with no pause lost 14 % of its level at x16 | Reproduced | none (artificial load) |
| Input recording | A character a serial card typed lost the mark that stops it being typed twice | By reading | `input_recording` |
| 68705 | The timer register's low bits, and its initial values with TOPT clear. The mouse does not use either | [B] MC68705P5 sheet pp. 8, 16 | `m68705_decode_smoke` |

The NEC printout comes from its *User's Manual for Apple Users* (archive.org), which prints a whole test program
and its result. Its tab distances are now a test.

## Grades raised

- [B] The host half of the SmartPort bus: Apple's own listing, *Protocol Converter Code for A//c*, 4 June 1985.
- [B] The 68705's cycle table; 1 = Sunday in the No-Slot Clock, against its own user's manual; the ImageWriter LQ's
  densities; the modem's S6 to S11 (S10 is 7, not 14); AmDOS's geometry.
- [B] The IWM's asynchronous write: when the first byte is taken, where in the cell a one falls, and that bytes given after an
  underrun are lost.
- [A] A die photo of a Zip Chip reads W65C02; a photo of an original Phasor shows how its speech chips are clocked; the delay
  of a taken branch exists on the NMOS part alone; a full line on the NEC returns with the next character.
- [C] UCSD Pascal's own source for the directory rules; Infocom's own interpreters for its disks.
- [A] by report: what RAM holds at power-on follows the maker of the chips.

## Not changed

- A UDP packet above 1472 bytes leaves whole; the W5100's sibling cuts it. Noted as a limit
  (cut since the [fifth round](bug-hunt-2026-12-30-round5.md)).
- Rev A of the IWM turns the drive back on at a mode write; POM2 models rev B.


## Unknown

- What the 8510A and the NEC do with a command letter they do not know.
- The speaker's level after a short low half: a scope on J18 would tell.
- Which jack of a Phasor belongs to `$Cn00`; the MusicSystem's filter, and the input of its interrupt counter.
- `$C800` conflicts beyond the two bytes measured, or on a //e.
- On a real //e any-key-down leads the strobe by about 10 ms; POM2 raises both at once.

## Not covered

Nothing was measured on a machine. ATA-2 and the 1983 edition of Sather could not be opened, so the claims that cite them were
not checked again. Not read: the built-in NAT, the SCC 8530, the formant voices, the SWIM manuals, the Eve and RVB Graph manuals.
