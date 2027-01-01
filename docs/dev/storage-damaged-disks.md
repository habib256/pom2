# Disk Commander: incomplete, cut short and unusual disks

How Disk Commander opens a disk with unreadable or missing parts, captures, partitions, and what stays read-only.

Files: `src/DiskImage_Catalog.cpp`, `src/SectorFields.h`, `src/diskcommander/` (`DiskCatalog.*`, `CaptureBlocks.*`,
`PartitionTable.*`, `DiskFileImport.*`, `DosDiskTools.*`)

- **NIB and WOZ 5.25"**: sectors are found by `gcr::findSectors` (rule in
  [the Formats page](inspector-disk-525.md#formats)) over two revolutions laid end to end. Cutting the track at the first
  FF FF instead would lose a sector, and with it the disk: 6-and-2 data holds FF FF too. A disk whose track 0 holds its own
  6-and-2 table is decoded with it.
- **Sectors missing** (`DiskCatalog::openIncomplete`): the disk is opened twice, the holes filled with $00 then $FF. What
  differs is unreadable, and a catalog that differs is refused.
- **Coverage**: of the 2 245 5.25" woz-a-day images, 1 481 open (372 before these rules). Not handled: formats particular to one title, and disks
  whose data checksum does not start from 0. Pinned by `disk_catalog_formats`.
- **3.5" captures** (WOZ type 2, MOOF) go through `captureBlocks35` (`CaptureBlocks.cpp`): `Disk35Image` decodes them, and
  `decodeTrackSectors` says which blocks verified, so `openIncomplete` works in blocks there. A2R and Trackstar images
  become a WOZ first. Pinned by `disk_catalog_media`.
- **Images cut short** (140 or 800 KB): the same mechanism (`openOddSize`), what is missing counting as unread.
- **Several volumes on a hard disk**: a catalog of partitions (`PartitionTable.cpp`), each read from the file when opened.
  Above 64 MiB only such a disk opens.
- **Writing into a partition**: a ProDOS partition of a host file (raw or an unlocked 2IMG, not one out of an archive) has a
  `VolumePlace` and is written there. `DiskFileImport::place` stages the partition's bytes alone; the commit streams a copy
  of the file with them changed, checks that they were what the panel showed, then renames it into place. The stamp of the
  whole file is not asked for: another partition may have changed. A mounted disk is refused.
- **`Dos33Disk::openUnusual`** takes a DOS disk whose VTOC `open` refuses; tried after every other filesystem.
- **DOS 3.3 tools** (`DosDiskTools.h`) compare the VTOC's map with what the catalog reaches; they only ever change a copy.
  Pinned by `disk_file_import`, over the window by the portable `diskcommander_smoke`.
- **`DiskCatalog::readOnly`** marks all of these, damaged hybrids and disks out of an archive included, and is what the
  panel's write commands check.
