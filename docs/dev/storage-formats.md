# Disk and tape formats: what reads, what writes back

Which image formats POM2 mounts, which backend takes them, whether guest
writes reach the file, and which test pins it.

Files: `src/DiskImage*.cpp`, `src/Disk35Image*.cpp`, `src/Block512Backing*.cpp`, `src/CffaCard.cpp`, `src/SmartPort*Unit.cpp`, `src/ProDOSVolume.cpp`, `src/CassetteDevice.*`, `src/MediaWritePolicy.h`

"Write back" means guest changes can be committed to the source image through
the atomic path ([how a write commits](storage-atomic-write.md)). Detached
session media keep changes in RAM for the next session capture and do not
overwrite the original. Host-folder writes materialize host files. Cassette
rows mean explicit recording export to an ACI/WAV destination, not
modification of the loaded program tape.

| Format | Bay / backend | Read | Write back | Pinned by |
|---|---|---|---|---|
| `.dsk` / `.do` 143 360 (DOS 3.3 skew) | 5.25" `DiskImage` | ✅ | ✅ | `disk_writeback_smoke`, `dos33_save_smoke` (real DOS 3.3 SAVE) |
| `.po` 143 360 (ProDOS skew) | 5.25" `DiskImage` | ✅ | ✅ | `prodos_save_smoke` (real ProDOS 2.4.3 SAVE) |
| `.nib` 232 960 (35 × 6656) | 5.25" `DiskImage` | ✅ | ✅ | `disk_writeback_smoke` (verbatim re-save) |
| `.nib` CNib2 223 440 (35 × 6384) | 5.25" `DiskImage` | ✅ | ✅ | `disk_cnib2_smoke` (load **and** write-back: the 6656 pad must truncate back to 6384, or the next load misdetects the format) |
| `.d13` 116 480 (13-sector, 5-and-3) | 5.25" `DiskImage` | ✅ | ✅ | `d13_roundtrip_smoke` |
| `.2mg` wrapping DOS / ProDOS / nib | 5.25" `DiskImage` | ✅ | ✅ | `disk_2mg_writeback_smoke` (header + trailer preserved byte-for-byte) |
| `.woz` 5.25" (WOZ1 / WOZ2, bit cells) | 5.25" `DiskImage` | ✅ | ✅ | `woz_writeback_smoke`: dirty quarter-tracks spliced back, header CRC32 recomputed over the payload written |
| `.woz` 5.25" **carrying FLUX tracks** | 5.25" `DiskImage` | ✅ | ✅ | `woz_writeback_smoke`: preserves untouched 125 ns flux positions, encodes delta bytes, grows full TRKS slots, updates the FLUX chunk offset, and honors INFO write protection |
| Raw `.po` / ProDOS-order `.2mg`, 409 600 / 819 200 bytes (400/800 KiB) | 3.5" `Disk35Image`, SmartPort/Liron or native Sony | ✅ | ✅ | `disk35_atomic_save`, `moof35_load`; 2IMG envelope preserved |
| Raw `.dsk` / `.image`, 400/800 KiB | 3.5" `Disk35Image` | ✅ | ✅ | Same raw payload and write-back as `.po`; protection follows media policy and file permissions |
| GCR `.woz` / `.moof` through SmartPort block calls | `Disk35Image::writeBlock` | ✅ | ❌ block writes; export to raw `.po` first | `woz35_load`, `moof35_load`, `disk35_flux_write`; capture preservation is a block-service restriction |
| GCR `.woz` / `.moof` through native IWM/Sony writes | `Sony35Drive` → `Disk35Image::writeFlux125ns` | ✅ | ✅ flux splicing, subject to file/container protection | `disk35_flux_write`, `sony35_write_head`; preserves timing and unrelated tracks/metadata |
| Raw/ProDOS-order `.2mg` 1 474 560 bytes (1.44 MB) | SuperDrive-mode SmartPort 3.5" unit | ✅ | ✅ | `superdrive_prodos_boot`, `moof35_load`; ordinary SmartPort/Liron and Sony units reject this geometry |
| MFM `.moof` 1.44 MB | SuperDrive-mode SmartPort 3.5" unit | ✅ | ✅ existing CRC-valid sector splices | `moof35_load`; original SWIM hardware and card CPU are not emulated |
| `.hdv` (nonempty 512-aligned payload, at most 32 MiB) | `Block512Backing` | ✅ | ✅ | `hdv_writeback_smoke` |
| ProDOS-order `.2mg` hard disk (payload at most 32 MiB) | `Block512Backing` | ✅ | ✅ | `hdv_writeback_smoke` (header + creator/comment trailer survive) |
| CFFA / IDE volumes | `CffaCard` → `Block512Backing` | ✅ | ✅ | shares the backing above |
| SmartPort units (`.po`/`.2mg`/`.hdv`) | `SmartPort*Unit` | ✅ | ✅ | `smartport_write_dispatch`, `smartport_mixed_units_smoke` |
| Host folder → ProDOS volume | `ProDOSVolume` | ✅ | ✅ | `prodos_volume_smoke` (decode → host files, collision-safe, idempotent) |
| `.wav` cassette | `CassetteDevice` | ✅ | ✅ | `cassette_wav_tail` |
| `.aci` cassette | `CassetteDevice` | ✅ | ✅ | `cassette_wav_tail` |

## Protection is not write-back policy

**Physical protection and write-back policy are separate contracts.** The host
file's read-only bit ([the notch](storage-notch.md)) and a container's
protection flag can protect a medium. GCR captures also refuse block writes
while native IWM writes can splice their flux. `setWriteBackEnabled` does not
override physical protection or turn a GCR block service into a flux writer.

`MediaWritePolicy.h` makes media writable by default;
`POM2_MEDIA_WRITE_DEFAULT=protected` disables file write-back. What that does to
guest writes depends on the backend:

| Backend | Under the protected policy |
|---|---|
| `DiskImage`, `Disk35Image` | fold it into their protection checks |
| `Block512Backing` | `isWriteProtected()` tests the container and host-file flags only: in-memory block changes are permitted, persistence is off |
| SmartPort wrappers | can impose additional policy |

`media_contract` pins these deliberate differences; do not infer guest
protection from a write-back flag alone.

## Size limits

The HDV payload bound is 65,536 blocks of 512 bytes (32 MiB). The backing-file
read is separately capped at 64 MiB to allow bounded 2IMG headers/trailers.
These limits do not make every such payload bootable or valid ProDOS media. A
`.hdv` suffix keeps a small volume on the hard-disk route; extension and
geometry still select the loader, whose content checks determine acceptance.
