# Disk Library window

How the library lists images, what its rows and "Mounted" block do, and who owns favourites and recents.

Files: `src/disklibrary/DiskLibrary_ImGui.cpp`, `src/MainWindow_DiskLibrary.cpp`, `src/StorageCoordinator_HdvBays.cpp`, `tools/dedupe_library.py`

## Lists

- The **All media** tab searches the same four cached scans as the 5.25-inch,
  3.5-inch, HDV and Floppy Emu tabs. Results are grouped by medium, so each row
  keeps its original mount/boot/context behaviour; an ambiguous WOZ can appear in
  both drive groups. The search box filters each group by relative path; an empty
  search shows the full grouped catalogue.
- The tree is used unless a search filter is active; a filtered view is a flat
  list of hits with full paths.
- **No sort selector**: one cannot group by folder and order by size at once. The
  Size and Date columns appear when the panel has room. Search sits between the
  mounted disks and the results.

Two traps in the tree:

1. *A flat lexicographic sort does not group directories.* `demo/PLASMAG.dsk` <
   `demo/digidream/DD.dsk` < `demo/zzz.dsk`, so opening a node on each prefix
   change emits `demo` **twice**: two `TreeNodeEx` with the same ID, sharing one
   open/closed state. The tree is a real nested structure (`TreeNode` with a
   `std::map` of children, name-ordered), folders before files at each level.
2. *ImGui applies tree indentation to the FIRST column only.* Name must be
   column 0; the star and the mounted dot are inline prefixes. A narrow star
   column at index 0 swallows the whole indent.

## Favourites and recents are host-owned

The panel has no `Settings` access: `MainWindow` holds both lists (persisted as
`library_favourites` / `library_recents`) and the panel reports a toggle through
`Result`, the same contract as the mounted-path list. Recents follow the panel's
mount *requests*, not the cards, so a CLI or drag-and-drop mount does not reorder
the list.

Each persists as one `state.cfg` value joined by **0x1F** (ASCII unit
separator): a disk path can legitimately contain spaces, commas, semicolons and
colons, so the separator has to be a byte a path cannot hold.

## Right-click menu

- **The favourite toggle is here, not a clickable star**: the row is a full-span
  selectable, an overlapping hit target is a reliable source of mis-clicks, and a
  left-click here cold-boots the machine.
- **"Write-protected"** is on every image, mounted or not, ticked from the scan's
  per-file permission (`Entry::readOnly`, one `status()` per file at rescan); a
  lock glyph prefixes a protected row. The host applies it through
  `StorageCoordinator::setMediaNotch`, then calls `noteNotch` so the row flips
  without re-statting a thousand files. Per disk, never per drive or card:
  [the notch](storage-notch.md).

## The "Mounted" block

One row per loaded medium, at the head of the window: an eject button, a lock
button, then "S6 D1: name". It covers the Disk II drives per card, the three 3.5"
drives, every hard-disk volume and every other loaded card bay. An empty drive
draws nothing.

- Eject reuses the per-tab requests (`request525EjectPath`,
  `request35EjectDrive`, `requestHdvEject`).
- The lock is the notch on the disk in that drive: `toggleNotchThroughDrive`,
  applied through `setDriveMediaNotch` like every drive-level tick, **so a
  diverted mount's copy is the file notched**, not the shown image. Its state
  comes from the mounted leaf's `isFileWriteProtected()` (a bay's
  `MediaBayInfo::fileWriteProtected`, **never `writeProtected`**, which folds in
  the process write default): live truth, no stat per frame.
- `CurrentlyMounted::hdvs` lists (slot, bay, path, notch) for the dedicated block
  card's image, every SmartPort bay of HDV kind that holds one, the SmartPort
  3.5" units past the second, and every loaded bay of every other
  MountableMediaCard (Liron, DAN ][, SCSI, a second block card). Each row ejects
  through `ejectMediaBay(slot, bay)`; the HDV tab marks them all.

## "Mount only" and "Mount + boot" of a hard disk

| Action | Target |
|---|---|
| Mount only | adds a volume, `StorageCoordinator::mountHdvIntoFreeBay`: the dedicated card while it has a free drive; else the first free bay among the SmartPort card's `unitCount()` (unit 1 retyped when nothing on the chain is loaded); else the first empty unit of a Liron, DAN ][ or SCSI chain. An empty bay is first given the HDV type through `setMediaBayType`. When all are taken: a refusal, nothing mounted |
| Mount + boot | unit 0 / the dedicated card: that is what the slot ROM boots |

Pinned by `hdv_free_bay`.

## Duplicates

A duplicate on disk is a duplicate in the browser. `tools/dedupe_library.py`
removes byte-identical images from `disks_5.4/`, `disks_3.5/` and `hdv/`. It
hashes only within same-size buckets, so a 1000-file library costs a handful of
full reads. Dry-run by default.
