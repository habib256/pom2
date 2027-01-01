# Disk Inspector: block devices and volume contents

How the block map of a hard disk (HDV, CFFA, SmartPort) is drawn, recorded and scanned, and at what cost.

Files: `src/BlockVolumeMap.*`, `src/Block512Backing.*`, `src/diskinspector/DiskInspector_BlockMap.cpp`,
`src/diskinspector/DiskInspectorView.*`

**A block map, not a platter**: POM2 models no geometry for an HDV or a CFFA, and drawing cylinders would be a grade-E
picture.

## Two views

- A ProDOS volume opens on the **Block map** tab (`drawAllocation`): one cell per block on a near-square grid, at least
  max(4 px, 0.45 em) a cell, scrolling when the volume does not fit, the legend under it; a click outlines the clicked
  block's file.
- Any other volume gets the pooled map on **View disk** (`drawBlockMap`): blocks in order on a grid (16 to 256 a row; 65 536
  blocks: 256 x 256), max-pooled per kind when the window has fewer pixels than blocks (the freshest access of each cell
  wins), lit in the [trail's](inspector-disk-trail.md) two colours. The tooltip gives the block number and its last read /
  write.
- Under the marks each block has the colour of what it holds. A fresh mark dims it, so an access reads blue or red over any
  of them; a block touched since the map began keeps a faint tint once its mark has faded (the Memory Heatmap's "trail").
  Below 3 px a block, lit cells spread to their neighbours (`dilateBlocks`) and the last block served is ringed. The map is
  no taller than leaves the controls in view.

## Recording, two levels in `Block512Backing`

| Level | What | Kept for |
|---|---|---|
| **activity stamp** | the last access, one integer, set at `readBlock`, `writeBlock` and the HDV card's byte port once the window has given the backing a clock (before, the paths test one function pointer) | every device; read by "Drive in use" |
| **per-block map** (`observeBlocks`) | 512 KiB of stamps for 32 MiB | the devices a pane shows, and every loaded block device while a pane is on "Drive in use", or the map of the volume it switches to would begin after the reads that caused the switch |

The window is drawn every frame so that the frame it closes, or stops being shown (collapsed, a docked tab behind another),
releases the maps. An eject drops the medium's map (`Block512Backing::eject`), since an empty bay leaves the inventory the
window releases from. The SDK's hard-disk states read whole volumes through `readBlock`, but no SDK host gives a clock, so
nothing is recorded there.

## What the blocks hold (`BlockVolumeMap`)

- Boot blocks, directories, bit map, index blocks, each file's data by kind (program, text, picture, other: by ProDOS type;
  a BIN of hi-res size on a hi-res page counts as a picture, grade F), free blocks, blocks marked used that no file owns,
  blocks past the volume's own count. Brighter with the number of different bytes in the block (blank, text, code, packed);
  every other file a shade darker so neighbours part.
- The legend (with counts) stands under the Block map grid; on the pooled map beside it, or under it in a narrow pane. The
  tooltip names the file and the byte offset.
- Not a ProDOS volume: contents only, on the density scale (blank dark blue, packed data gold).
- **`BlockVolumeScan` works in slices**, one per window frame: under the lock (`gather`) at most 48 directory / index blocks
  followed and 512 KiB copied (and, once the walk is done, the bit map's blocks: 8 KiB at most), then `digest` unlocked;
  about a second for 32 MiB. The pooled map and a 3.5" disc's Contents picture show it as it is built, the Block map tab
  once it is finished.
- A rescan follows the writes the block trail counts, at most once a second, the finished map staying on show; Refresh and
  the window's reappearance force one.
- **Trap: it reads through `peekBlock`, never `readBlock`** (`Block512Backing::peekBlock`; a 3.5" disc through
  `Disk35Image::peekBlock`, a 5.25" ProDOS disk through the pane's own sector copy). `readBlock` is the guest's access: it
  would light the map and start the disk turbo (pinned by `disk_inspector_devices`).
- Every block is claimed once and every number range-checked, so a hostile volume ends the scan after one visit per block
  (`disk_head_trail`: random bytes, loops, truncation).
