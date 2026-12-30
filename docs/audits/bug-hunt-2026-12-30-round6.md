# Bug hunt of 2026-12-30, sixth round

Ten passes over the code left by the [fifth round](bug-hunt-2026-12-30-round5.md): its own corrections first, then the
areas it had not read. Every defect below was checked in the code before it was changed.

## Defects corrected

| Where | What was wrong | Source | Pinned by |
|---|---|---|---|
| Built-in network | **A defect of the fifth round**: a name the host's own hosts file blocks (`0.0.0.0`) was asked of the DNS server, which answered it | Reproduced | `builtin_nat`, `w5100_name_resolver` |
| Built-in network | In `64:ff9b:1::/48` the IPv4 address was looked for in one place only | [B] RFC 6052 § 2.2, RFC 8215 | `builtin_nat` |
| Hayes modem | It started with carrier off, so `PR#2` with Apple's ROM waited for ever before a number could be dialled; `AT&C` moved DCD without its interrupt | [B] Hayes 44-012 p. 1-21 (text); [B] SY6551 p. 3-174 | `ssc_keyboard_bridge`, `ssc_acia_smoke` |
| Super Serial Card, POM2's own page | `$Cn07`, the output entry, read a key instead of printing | [B] SSC manual Tables A-9, A-12 | `ssc_firmware` |
| Super Serial Card, sessions | A byte received before the save was taken for one already typed, and lost | Reproduced | `session_cards_net` |
| 3.5" write | It went on erasing after an underrun, until the next access | [B] US 4,742,448 col. 10, IWM specification p. 3; [A] a Liron's /WRREQ | `iwm_device_smoke` |
| 3.5" read | Each window was one clock too long at its end and too short at its start | [B] IWM specification rev 19 p. 4 | `iwm_device_smoke` |
| Workstation Card | Bytes of a refused AppleTalk frame outlived it | [B] Zilog SCC manual | `scc8530_sdlc_recovery` |
| MC6821 | An interrupt stayed up when its line became an output | [B] Motorola data sheet | `mc6821_smoke` |
| //e, `$CFFF` | After an access to `$C3XX` it read the internal ROM; the slots drive the bus in that cycle | Inferred from two drawings of the MMU | `iie_c8xx_smoke` |
| Apple SCSI card | A stopped disk stayed ready; RESERVE, RELEASE, SEND DIAGNOSTIC and READ DEFECT DATA, which the ROM sends, were refused | [B] SCSI-2; [C] the card's ROM | `apple_scsi_firmware` |
| DAN ][ | An unknown command waited for parameters for ever | [C] the card's firmware | `dan2_card` |
| ROM Status | It listed the Enhanced German set with half its files | Reproduced | `rom_inventory` |
| Applicard | Its boot ROM ran 1.8 times too fast: four wait states a memory cycle | [B] schematic; [A] two boards; the link E8-E9 is inferred | `applicard_card` |
| Sound/Speech I voice | The filter that shapes the noise of S, F, SH let everything through; two terms were swapped in MAME's code | [B] US 4,433,210; the circuit is [D] | `mockingboard_smoke` |
| ImageWriter I | Custom characters printed as text; graphics past the edge were dropped; it obeyed ten commands it does not have; DEL printed; `ESC L`, faulty tab lists, `ESC R` with a control code, a refused `GS` load; five proportional widths | [C] its own ROM (8510B-APL.bin, SHA-1 1602786a); [B] manual Part I pp. 65-68 | `imagewriter_residue` |

## Grades raised

- [A] An edge inside the rev A IWM's half window shifts a 1 (not modelled); the Passport MIDI board has no crystal.
- [A, by report] The Europlus crystal's marking; the SC-01A's closure delay, from line recordings of a real chip.
- [B] What the IWM does with its last cell at an underrun; hunting again after an LLAP frame; the width of the //e's
  KSTRB; any-key-down before the strobe (a departure of POM2's); the MusicSystem's factory interrupt rate; the Video-7's
  rotated colour codes; the Hayes factory profile.
- [C] The AppleColor card's double lo-res, 160-dot and foreground/background modes, from Apple's demo driver; when the
  ImageWriter I returns its carriage.

## Corrected downwards

- Which SC-01A update moves the noise path and the voice amplitude is [F]: the patent and the die's reading disagree.
- `$C071/5/7` as bank registers of a RamWorks III are [E].
- Two manual pages, one part number and one standard's committee were misquoted.

## Not changed

- **The 6551 receives with DCD off here**; Synertek's does not ([B] p. 3-174). Written down in `SuperSerialCard.h` with its
  reason, beside the two departures already there.
- The SC-01A's pitch counter chops unvoiced noise too ([D]); the patent gates voiced sounds only.
- Some twenty glyphs of the ImageWriter I differ from its ROM by a dot or a column. The published drawings stay: the ROM is
  Apple's, and its shapes are not copied here.
- ImageWriter I, small: a bad digit in a count, `ESC s` before `ESC p`, two backspaces, a second BOF in a `GS` load
  (all four corrected with the [seventh round](bug-hunt-2026-12-30-round7.md)).
- The Video-7's hi-res table stays [D]: its manual's "6 color HIRES" may only be a count.

## Unknown

- The level of the SC-01A's noise, and its gate: one wide-band line recording of a real chip saying S would tell.
- `$CFFF` on a real //e after `$C3XX`; the //c's KSTRB; a rev B IWM and an edge between its filter and its half window.
- The Applicard's link E8-E9 (continuity), or its ROM's timeout with a stopwatch: 154 s here, 84 s without the link.
- What clears an 800K drive's eject latch; the clock divider of the Passport card; the colours of the AppleColor monitor.

## Not covered

Nothing was measured on a machine. Not read: the Disk II card and its images, WOZ writing, the DOS 3.3, CP/M and Pascal
volumes, the Grappler and the parallel cards, the Echo+ and the floppy sounds, the bodies of the SSI 263 and TMS5220, the
RamWorks code, the E-Z Color's sources, the Eve and RVB Graph manuals.
