# Disk Inspector: 5.25" surface, Formats, Timing

What the 5.25" picture draws, and how each slice is classed as readable by DOS, non-standard or damaged.

Files: `src/DiskSurfaceMap.h`, `src/DiskFormatMap.*`, `src/SectorFields.h`, `src/diskinspector/`

## Surface

Flux transitions per 1/1024 turn, one ring per quarter-track (WOZ) or per track (sector images), track 0 at the rim. The
flux is copied under the lock (`surface::copyRows`, rows sharing a WOZ track share the copy), counted and read without it.

## Timing

The inspector copies the selected track's unprojected WOZ FLUX timestamps and period under `stateMutex` and bins the
intervals outside the lock. The 125 ns bins include the interval from the last transition to the first on the next
revolution. Intervals of 16 µs or more have a separate count. Selecting a track or clicking Refresh takes a fresh snapshot.

## Formats

Owner, 2026-12-12: tick *Formats*, the default, only with *Color*. The tooltip names the field, its sector and the reason.

| Colour | Slice |
|---|---|
| density colours | a stock DOS 3.3 RWTS would read it: address field, data field, sync, a gap (sync bytes read out of step after a splice, and up to three other bytes) |
| orange scale | non-standard: RWTS would not read it |
| red | damaged: a DOS field whose bytes are wrong, or three zero cells in a row |

`DiskFormatMap.*`: flux → cells (interval / 4 µs, rounded) → disk bytes through the shift register (three revolutions, the
middle one painted, each slice taking the kind that covers most of its cells) → fields as RWTS reads them:

- [C] RDADR16 $B944 / epilogue $B990, READ16 $B8DC (D5 within 31 reads) / epilogue $B934, 6-and-2 table $BA29, read off the
  System Master's T0 S2-S4.
- [C] The DOS 3.2 master's RWTS runs the same code for 13 sectors, D5 AA B5 and 154 + 256 5-and-3 nibbles.
- **Where the 31 reads start**: where READ's first read falls. [C] measured by running each master's RWTS through its boot
  (`pom2_headless --trace-file`): 96 CPU cycles after the LDA that returns the address field's AA on DOS 3.3 (87 reads, all
  equal), 91 on DOS 3.2 (30 reads), taking the byte still held in the data register then (8 CPU cycles, 16 after a sync
  byte: the hold windows in docs/dev/card-disk2.md § Disk II card (`DiskIICard`)), else the next: the third byte after the AA on a DOS-formatted track, so a
  data field may sit behind at most 31 sync bytes.
- **The window**: RDADR's LDA / BPL loop reads the AA 0 to 6 cycles after it finishes, a phase that changes each revolution;
  RWTS retries ($BDC9 DEC $0578), so the window runs from the earliest first read to 31 reads after the latest.
- A field without DE AA where RWTS looks for it is non-standard and ends at the next D5 AA (a custom format with shorter
  fields behind the same marks, the fastloader demo's, keeps its marks). Only a field with DOS's layout can be damaged.

**Formats named though non-standard** (still orange):

- **RW18** (Broderbund, six 768-byte sectors a track behind D5 9D): recognised by its whole address field, named with its
  track and sector, and damaged if its checksum fails ([C] measured on nine woz-a-day disks, layout in `DiskFormatMap.h`).
- **DOS sectors behind other marks, and the 10-sector 4-and-4 disks** (SSG, Nibbles Away II), found by `gcr::findSectors`
  (`SectorFields.h`): an address field that checks and names its track, then a data field whose XOR is 0, the pair of marks
  being believed when it announces at least half the track's sectors. Disk Commander reads its catalogs through the same
  function: [damaged and unusual disks](storage-damaged-disks.md).

## Tests

`disk_format_map` (the 31/32 sync edge included). `disk_inspector_ui_probe --surface PATH` renders one image;
`disk_inspector_ui_probe --flux PATH` renders a known capture's Timing view.
