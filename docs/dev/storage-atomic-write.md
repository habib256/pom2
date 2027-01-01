# How a write reaches the disk (`AtomicFileReplace.h`)

How every write-back replaces a file atomically and durably, what the temp file is
called, and who sweeps the debris of a crash.

Files: `src/AtomicFileReplace.h`, `src/SnapshotIO.cpp`, `src/StorageCoordinator_Internal.cpp`, `src/main.cpp`

Every write-back path writes a **sibling temp file** in the target's directory
(same filesystem, so the rename cannot fail cross-device), then commits through
`pom2::replaceFileAtomic`. **Never `trunc` the user's own file**: an ENOSPC /
removable-media / network-share failure part-way would leave the ONLY copy of the
disk truncated, since the rest of it lives in RAM.

| Writer | Carries the original's permissions onto the temp |
|---|---|
| `DiskImage`, `Disk35Image`, `Block512Backing` (`replaceMediaFileAtomic`) | yes, so a read-only image stays read-only ([when the mode is read](storage-notch.md#entry-points)) |
| ProDOS host folder (`ProDOSVolume`) | yes |
| `Settings`, `PrinterHistory`, `CassetteDevice`, everything through `writeFileAtomic` (the ImageWriter exports, `ImageWriterPdf.cpp`) | no: a read-only target comes back writable, as a POSIX rename gives it |

## The temp file

- **Name**: unique per process and per call (`tempSiblingPath`):
  `<path>.<pid>-<counter>.pom2tmp`. With a fixed `<target>.tmp`, two POM2 instances
  on one `$HOME`, or one instance writing the same image twice, truncate each
  other's in-flight write and publish a file made of both. `prepareTempPath` still
  runs on the result: a name being unlikely is not a path being safe.
- **Place**: next to the REAL file. `tempSiblingPath` resolves the target through
  `resolveReplaceTarget` first, so an image symlinked onto another volume never
  fails with `cross_device_link`. `replaceFileAtomic` **follows** a symlinked target
  rather than replacing the link. Pinned in `atomic_file_replace` by the rule itself
  (the temp's directory is the target's).
- **No write-back keeps a fixed temp name**: `SnapshotWriter`'s file-backed
  constructor uses `tempSiblingPath` too (`snapshot_io_smoke`). Three writers outside
  the write-back family still do: `pom2_corpus --bless` (`<expected>.tmp`,
  `pom2_corpus.cpp`), the ROM download (`<dest>.part`, `RomFetch.cpp`) and the Paint
  editor's save (`<path>.hgrtmp`, `hgrpaint/IHgrPaintHost.h`).

**Debris from a crashed write is swept.** A POM2 killed mid-write leaves
`<target>.<pid>-<n>.pom2tmp` beside the image, and inside a **served ProDOS folder**
that file would be scanned into the next volume as a guest-visible file.
`sweepStaleTempSiblings` removes them: the config directory once at startup
(`main.cpp`) and an image's own directory on mount (`sweepMountDirDebris`,
`StorageCoordinator_Internal.cpp`). `*.pom2tmp` is also in `.gitignore` and in the
manifest's `denyglob`, so debris can reach neither the repo nor a package.

## Durability

A rename is atomic for a *reader*; it promises nothing about a power cut. So
`replaceFileAtomic`:

1. `fsync`s the temp file's contents **before** the rename publishes them;
   otherwise the directory entry can reach the journal while the data blocks are
   still in page cache, and the user finds a 0-byte file;
2. renames (Windows: `MoveFileExW` + `MOVEFILE_WRITE_THROUGH`);
3. `fsync`s the parent directory so the rename itself survives, best-effort: plenty
   of filesystems refuse that, and no refusal invalidates step 1.

What `fsync` reaches differs: on Linux it flushes the device's write cache too ([B]
fsync(2), Linux man-pages); on macOS it stops at the drive, whose cache may hold the
data "for quite some time" and write it out of order ([B] Apple fsync(2) man page).
So a **media image** (`replaceMediaFileAtomic`) asks for `F_FULLFSYNC` on macOS,
which "asks the drive to flush all buffered data to permanent storage", and falls
back to `fsync` where the file system refuses it (`syncFileContents(…, full)`).
Every other writer keeps the plain `fsync`: one whole-drive cache flush per settings
save was not worth it. Giving it to every writer is one line in `replaceFileAtomic`.

**Failure policy.** A real I/O error (EIO/ENOSPC) fails the save, so the caller keeps
its dirty state and the user can retry. A filesystem that merely *cannot* honour the
flush (EINVAL/EOPNOTSUPP: network mounts, Emscripten's MEMFS) reports success,
because failing every save over a missing guarantee is worse than saving without it.

Pinned by `atomic_file_replace`.
