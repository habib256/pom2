# Disks from a URL or an archive (`MediaSource`)

What POM2 may fetch, how an archive becomes a mounted disk, and how the
`media_cache` files are named, kept and moved.

Files: `src/MediaSource.{h,cpp}`, `src/ZipMember.{h,cpp}` · 7z reader:
[storage-7z.md](storage-7z.md) · claims and lock files:
[storage-media-locks.md](storage-media-locks.md)

`resolveMediaSource(source, cacheDir)` runs before any mount and **outside
`stateMutex`**. Callers: the CLI positional (before the window),
`insertAndBootImage` (drops, Insert disk and boot), `mountEmptyDrive` (a drive's
picker, a drop on a drive), File ▸ Open disk from URL (download on a guarded
thread, can be cancelled), `pom2_headless --disk`. A dropped zip with no disk
falls through to the ROM import; if nothing installs, the refusal is the
archive's own error (`explainMediaSourceRefusal`), not "no disk format".

Pinned by `media_source` (archives built in the test, an unreachable URL);
checked by hand against Asimov.

## Fetching a URL

The host's curl, http allowed.

| Rule | Detail |
|---|---|
| Size cap | 34 MiB; 136 MiB for a .zip/.7z/.gz URL, or for a body whose first bytes are a zip, gzip or 7z (an extensionless `…/download?id=12`). `mediaDownloadCeiling(url, head)`: curl gets the larger cap, POM2's own poll holds a body to the disk's unless its magic says archive. Same caps for an archive on disk |
| Redirects | Followed by POM2 itself, at most 5, within http(s), never to a local host: localhost, 127/8, 0/8, 169.254/16, ::1, fe80::/10 (`mediaHostIsLocal`) |
| `--no-location` | Given to curl, so a `location` line in the user's `.curlrc` cannot make it follow redirects past these checks |
| Pinning | A name is resolved once in BOTH families (an IPv6-only host is a host) and pinned with `--resolve` (`mediaResolvedHostAllowed`) |
| fe80::/10 beside public addresses | Left out of the pin, not a refusal: a router's multicast DNS adds the machine's own to a name's answer, and curl, held to the pin, cannot reach it. Alone it is refused, as every other local range is wherever it appears |
| The URL the user typed | Same check, except that a host they named local (localhost, 127.0.0.1) is theirs to reach; any other name that resolves to this machine is refused before curl runs |
| Host spelling (`splitUrl`, every hop) | Refused: a `%`, a space, a control byte, a non-ASCII byte, an IPv6 zone. curl decodes `127.0.0.%31`, which the checks would take for an unknown name. An accented host is written in its `xn--` form |

**A proxy is used only when it is the one way there** (owner's rule, 2026-12-23).
`mediaProxyFor` reads `http_proxy` (lower case only), `https_proxy`, `all_proxy`,
minus `no_proxy` (names, addresses and CIDR blocks, or `*` alone). For each hop,
first or redirect:

1. Direct first: `--noproxy '*'`, the pin in force, 8 s to connect, 30 s of silence
   at most, a failure within 7 s (a 503) retried ([F] chosen, not measured).
2. The proxy is asked only when the name does not resolve on this computer (a plain
   host name only, and not for a SOCKS4 or `socks5://` proxy: curl resolves the name
   itself for those), or when curl finds no way to the server (`curlFoundNoWay`) and
   no header came back. A server that answered, even 404, was reached.
3. That request carries `--noproxy ""`: POM2's reading of `no_proxy` decides, not
   curl's, which varies with its version. The log says when the proxy is used.

The pin has no effect through a proxy: curl sends it the name, so the fence is then
the proxy's own rules. What POM2 can still see stays refused: a local address, or a
name that resolves to one here. A host the user named local never goes to the proxy,
whose localhost may be another machine. A proxy named only in `.curlrc` is not seen,
and curl uses it for every hop.

**What a body must be.** An HTML / XML page (a soft 404), or plain text smaller than
any disk (116 480 bytes), is refused and never cached; a stale one is dropped on the
next resolve. A zip or gzip served under a name without the extension gets it, so it
is unpacked (`mediaBodyIsWebPage`, `mediaArchiveExtension`).

## Archives

- **`.gz`** (`ZipMember.h` `gunzip`): every member in turn, zero padding after the
  last allowed; FEXTRA/FNAME/FCOMMENT skipped, FHCRC verified, the whole size capped,
  ISIZE and CRC-32 checked.
- **`.zip` / `.7z`**: the first member whose extension a drive takes
  (`__MACOSX/._*` skipped).
- **The archive's own `.m3u`** (the first in the archive's order) decides which disk
  that is and the order of the set, read as the libretro core reads one
  (`archive_content.cpp`): lines relative to its folder, matched as spelt then
  case-blind, `#` lines and `|label` dropped, disks it does not hold skipped, a
  playlist that names none of the archive's disks ignored. The order is kept as
  `<key>.m3u` in the cache, one leaf a line; no `-` after the key, so no member's copy
  can take that name. `mediaSetOf` returns the playlist's disks in that order, or with
  none every `<key>-` disk by name.

## The cache: `<user data>/media_cache/<key>-<name>`

- **Key**: the URL, or the archive's CANONICAL path (`weakly_canonical`: a symlinked
  folder or another case is the same file) + size + date. A changed archive is
  unpacked afresh; an unchanged one reuses the copy and **keeps what the guest
  wrote**.
- Only a URL loses a `?query` / `#fragment` from its name; in a local path, a member
  or a gzip FNAME, `#` and `?` are part of the name.
- **A downloaded archive (or ShrinkIt / DiskCopy / A2R file) that does not open or
  convert is removed from the cache** by the resolve that fails on it. A cache hit
  opens no socket, and nothing in the UI empties the cache, so a truncated zip or a
  non-HTML error body would otherwise refuse that URL for good. A local file the user
  gave is never removed.

**Names.** Each disk of a set has its own `<key>-<leaf>`; two members named alike take
their folder or a `~N` into the leaf. Two names are one cache file when the host would
store them as one: `nameFold` compares only the ASCII a name comes down to (an accented
Latin letter is its base, a ligature its letters, any other character nothing), coarser
than APFS / HFS+ (any case, either normal form) and NTFS (any case). So a composed and a
decomposed "Été.dsk", or "été.dsk" and "ÉTÉ.DSK", get two files, the second with a `~N`.
A name a host could not take with the key and a temporary's suffix around it (over about
200 bytes) is cut to 160 bytes, its extension kept: a zip or 7z member, a gzip's name, a
ShrinkIt or DiskCopy disk, a URL's last segment (`cacheLeaf`, `mediaUrlCachePath`). A
gzip's, an exchange disk's or a URL's copy already cached under a whole name that fitted
keeps it; a member's moves with the layout, below.

## Moving copies an older POM2 cached

`<key>.leaves` records that a set's move was made; its words say which layout the files
follow (`leafLayout`):

| Marker | Layout | Move |
|---|---|---|
| absent | an older POM2's bare names, one copy shared between members | `sharedLeafMoves`: moved once to the member it holds |
| "one cache file per disk of the archive" | builds of 2026-12-01 and 12-02: names told apart by ASCII case alone; the first of them did not cut a long name | `asciiCaseLeafMoves`: each member's file goes from that layout's leaf to its own new one, never a file that is by its name some member's copy now, never into a taken name |
| the current words | the layout above | none |

A ShrinkIt disk's copy those 12-01/12-02 builds tagged under its whole name keeps it.

- **The move waits while a drive holds one of the files it would rename** (one restored
  at launch from its cache path, say): renamed under a mount, the drive would save into a
  name the cache no longer serves. `mediaFileIsMounted` compares as files. Meanwhile the
  open is served the older names as they stand, no marker is written, and the next open
  after the eject makes the move.
- A copy under the 32-bit key of before 2026-11-07 (`adoptLegacyCopy`) follows the same
  rule: held, or its rename refused, it is served where it stands. The drive's menu still
  offers the archive's other disks, written under the new key (`mediaSetOf` learns that
  key from the resolve, for this process).
- **A ShrinkIt, DiskCopy or A2R copy is never in a drive itself**: the disks converted out
  of it are, keyed by the copy's PATH (`fileKey`). A move of such a copy waits while a
  drive holds one of those disks (`cacheCopyInUse`) and takes them along to the key of the
  new path (`moveCacheCopy`, undone if a rename fails half-way). Renamed alone, the copy is
  converted afresh and the saves stay behind.
- **Two resolves never move an older copy** (`OlderCacheCopies::Leave`): the command
  line's, which runs before the drives remembered from the last session are restored, when
  nothing can say which cache files they hold, and `pom2_headless --disk`'s.
