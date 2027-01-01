# 3.5" images (`Disk35Image`): blocks, WOZ and MOOF

What a 3.5" image file can be, how a flux capture is read and written, and which
writes are refused.

Files: `src/Disk35Image.{h,cpp}`, `src/Disk35Image_Bitstream.cpp`,
`src/Disk35Bitstream.h`, `src/Sony35Gcr.{h,cpp}`. Related:
[the mechanism](storage-sony35-drive.md), [track layout](storage-sony35-gcr.md),
[5.25" WOZ](storage-woz.md).

`Disk35Image` loads 400K and 800K `.po`/`.2mg`/`.2img`, `.woz` and `.moof`, and
1.44 MB images for the SuperDrive.

## WOZ/MOOF captures

`Disk35Image` keeps both the captured track and a decoded block projection.
`loadBitstream` reads WOZ2/MOOF chunks; `Sony35Gcr` decodes GCR sectors.

| Write | Path |
|---|---|
| Native IWM flux, on a capture | `Sony35Drive::writeFlux` and `Disk35Image::writeFlux125ns` splice the transitions, preserving 125 ns timing and unrelated tracks/metadata; `Disk35Image_Bitstream.cpp` serializes the edited capture. Allowed when file/container protection and write-back policy allow it; `setWriteBackEnabled` never overrides physical protection |
| Blocks, on a GCR capture | **refused**: export the decoded contents to a raw `.po` |
| MFM MOOF sector splicing | a separate SuperDrive-only block path; it does not imply native Sony MFM support |
| Flux, on a raw block image | `Sony35Drive::decodeAndCommit` updates blocks from the written track and checks the latched track/head (`sony35_write_head`) |

**The block projection is read by INTERVALS** (`decodeTrackSectors`,
`Disk35Bitstream.h`): each gap between two transitions is a whole number of cells,
whatever their absolute time. A controller lays bits at its own period (the IWM's 14
ticks against a 14.3-tick cell on track 0) and a capture's speed varies, so rounding
absolute times to a fixed grid slips a bit every few dozen and every IWM-written sector
reads as zeros. The grid (`originalBitCells`) still supplies the sectors the intervals
do not, and is where an MFM block write looks for its field: a write to a sector only
the intervals can read is refused. Pinned by `disk35_flux_write` (14-tick track, live
and reloaded) and `moof35_load` (a 1.44 MB capture 2 % fast).

**The track is a circle.** Walking it once loses the sector straddling the seam: ~1 per
track-side, ~150 blocks on an 800K disk. The loader walks one revolution plus an overlap
and de-duplicates by block.

**Damage.** A map entry whose track record cannot be read (a count larger than its
blocks, blocks past the file) mounts the image read-only with
`Disk35Image::integrityWarning()` set, as a 5.25" WOZ (said in red on the //c+ 3.5" and
SmartPort panels, the detail in the tooltip). An absent track or a zero count is not
damage (`moof35_load`).

**Routing.** `classifyDiskForSlot` reads `INFO.disk_type` rather than the size (flux size
describes the dump, not the payload), so an 800K 3.5" WOZ reaches the Sony bay, not the
Disk II. A 5.25" WOZ mounted in the 3.5" bay is refused by name, and vice versa.

`woz35_load` pins a synthetic WOZ2 built with an INDEPENDENT encoder (written from MAME
`build_mac_track_gcr`, not POM2's tables: a test sharing them could not catch a bad
table), round-tripped byte-exact across a zone boundary on both heads.
