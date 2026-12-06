# ProDOS host-folder sync audit — 2026-12-06

The audit focused on write-back to a real host folder, where a failed read
can destroy the only complete copy of a file. It followed the decoder in
`ProDOSVolume.cpp` through `Block512Backing::commitWriteBack` and the storage
coordinator's eject paths.

## Reproduced defects

- **Truncated host file.** The second pointer in the master index of a
  129 KiB tree file pointed just past the volume. The decoder logged a
  warning, replaced the existing host file with its 128 KiB prefix and
  reported success. A bad data pointer in a sapling or tree reached the same
  write path. The decoder now discards the prefix before any host write and
  reports the affected file.
- **Successful status after an incomplete directory walk.** A next-block
  pointer just past the volume stopped the directory scan with a successful
  status. The decoder now fails the sync, allowing the caller to retain
  pending guest changes. Valid files written during the same pass stay
  on the host.

## Checks and documentation

`prodos_decode_safety` covers the master index, both kinds of data index,
preservation of the existing host bytes, a valid sibling write and the
directory chain. The sparse-file cases in `prodos_volume_smoke` cover zero
pointers and valid holes.
`storage_folder_eject_race` covers individual and bulk eject, retention of the
mounted dirty volume and a successful retry after repairing the pointer.
The seven targeted CTest cases passed on macOS, including these two tests.

The user guide describes the partial-sync behavior. The decoder header
documents failure on an incomplete directory walk, and the source comments
reflect the builder's tree-file support and the directory entry's 24-bit EOF.
The findings concern host-file persistence and do not depend on Apple II
hardware behavior.
