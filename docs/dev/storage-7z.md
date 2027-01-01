# .7z archives (`SevenZipArchive`)

Which 7z methods POM2 reads, how the decoder is built and linked, and what bounds
its memory and work.

Files: `src/SevenZipArchive.{h,cpp}`, `src/third_party/lzma/`,
`cmake/Pom2Lzma.cmake`, `src/third_party/lzma/Pom2LzmaPrefix.h`. Callers: `MediaSource`
([storage-media-source.md](storage-media-source.md)) and the libretro core
(`archive_content.cpp`).

One reader for both, over Igor Pavlov's LZMA SDK: 7-Zip 24.09's `C/` decoder,
public domain, byte-identical in `src/third_party/lzma/` (`POM2_VENDOR.md`: source
archive and its SHA-256). It decodes LZMA, LZMA2, PPMd, the
BCJ/BCJ2/ARM/ARM64/PPC/SPARC/IA64/RISC-V filters, Delta and "copy": what 7-Zip,
p7zip and libarchive write by default. Deflate, BZip2 and AES are not in the C
SDK: such a member is refused as UNSUPPORTED, in those words, and the player
unpacks it on the host.

## Build

- **OBJECT library `pom2_lzma`**, C, hidden visibility, PIC, linked by every
  target that compiles `SevenZipArchive.cpp`. Its objects land in the target
  itself, so the static web core (`LIBRETRO_STATIC`, merged by an MRI script)
  carries them with no second archive.
- **Every SDK name is renamed `pom2_lzma_<name>`** (`Pom2LzmaPrefix.h`, forced
  first into each SDK file and included first by `SevenZipArchive.cpp`). RetroArch
  links its own, older copy of this SDK (`deps/7zip`): a static core with the plain
  names collides with it at link time. A newer SDK may add names:
  `nm -g --defined-only` over the objects must show only `pom2_lzma_` ones.
- **Unaligned reads are the SDK's design** on x86 and arm64
  (`MY_CPU_LE_UNALIGN`): a `POM2_SANITIZE=…undefined…` build compiles `pom2_lzma`
  with `-fno-sanitize=alignment`, every other check kept.

## Bounds

- **A 7z decodes a solid block whole.** Every block's declared unpacked size is
  checked against the caller's ceiling at `open`, before anything is decoded
  (256 MiB on both sides). The SDK allocates through a capped `ISzAlloc`, because
  a PPMd header names its own model size (16 MiB from libarchive for five bytes,
  192 MB at 7-Zip's `-mx9`, up to 4 GiB from a hostile one): the cap is
  `max(block + 1 MiB, 256 MiB)`.
- **The same ceiling bounds the whole reader, counted per decode.** The reader
  keeps one decoded block, so going back to a block decodes it again, and a few KB
  of archive can name a thousand blocks of 256 MiB of zeros. Every decode is
  charged its block's size before it runs (`decodedBytes()`), and the read that
  would pass the ceiling is refused, whatever the order. An entry with no bytes (a
  folder, an empty file) decodes nothing.
- **The callers read block by block.** The desktop reads the set's other disks
  grouped by block, the mounted disk's first; `capSet` stops the set at what the
  reader will count: what it decoded already (the playlist's block), then each
  block once. A disk already in the cache costs nothing, so a set cached whole
  stays whole. The libretro core goes by name: a read that leaves a block whose
  members are still to come takes that block out of the reader (`takeBlock`) and
  reads them from it later (`SevenZipMembers`), so what is in memory at once is
  never more than the blocks decoded.
- Grouping by block never decides which disk fills a cache file: with older cache
  names kept (`keepBareLeaves`), a disk is written only once every earlier disk
  whose leaf folds like its own has its copy.

## The reader decodes a block itself

`SzAr_DecodeFolder`, then the member's slice and CRC as `SzArEx_Extract` does
them, into a buffer that becomes the cache only once the decode succeeded.
**Do not go back to `SzArEx_Extract`**: it marks the block cached before decoding
it. Kept after an UNSUPPORTED, the next member is read out of a half-written buffer
and reported as a CRC failure ("damaged", sending the player to download a good
archive again); flushed instead, a member failing its own CRC drops a good block,
and each later member decodes and counts it again.

So a member's CRC failure leaves its block decoded, and a block that fails to
decode is refused from then on as it failed (unsupported or damaged) without
being decoded and counted again, except for lack of memory, which another try may
find.

## Browser build

The same `MediaSource`: the file selector (`wasm/browser_files.js`) and the links
(`?url=`, `?sNdM=`, `wasm/setup_link.js`) pass a `.zip` / `.7z` / `.gz` through as
it is, and the boot positional or `--mount` unpacks it. The cache is under
`/home/web_user` (MEMFS) and lives as long as the tab. `mediaSourceOf(local)`
names the archive the RETURNED image came out of, so File ▸ Copy link puts the
archive's URL in the link, only for that image: another side of the set is not
what the link would boot.

## Tests

- `seven_zip_archive`: LZMA, LZMA2, PPMd and BZip2 archives written by bsdtar,
  every byte of one flipped in turn, every truncation; § 2 an unsupported block;
  § 5 the decode count, on blocks of MiB of zeros from the writer in
  `tests/SevenZipFixtures.h`; § 6 damage inside a block and `takeBlock`.
- `media_source` §§ 6, 12 and 13; `pom2_libretro_formats` (7z archives written by
  Python's liblzma from `7zFormat.txt`, booted through the core).
- Browser: `browser_files`, `wasm_setup_link`, `wasm_links_smoke` (a "copy"-method
  7z served over HTTP, booted in Chrome, its link copied back).
