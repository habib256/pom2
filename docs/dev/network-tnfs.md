# TNFS disk downloads

How a `tnfs://` positional disk is fetched, cached and pruned, and what bounds the fetch.

Files: `src/TnfsClient.*`, `src/TnfsMedia.*` · User view: [USER-GUIDE](../USER-GUIDE.md)

`tnfs://host[:port]/path/image.po` on the command line fetches the image into a
per-user cache and boots it like a local file. No FujiNet peer is needed.

## Cache

- `tnfs_cache`, beside the settings store. A hit opens no socket: the second run
  works offline.
- Keys hash host + port + path and keep a sanitized readable tail. An unchanged key
  reuses a nonempty file **without remote size/content validation**; a renamed remote
  path makes a separate entry. Guest writes affect the cached copy, not the server.
- `pruneTnfsCache` sweeps by mtime against `kTnfsCacheBudgetBytes = 512 MiB` after a
  successful new download only (a hit refreshes mtime and does not sweep). It removes
  only images still exactly as fetched (size and FNV-1a 64 in the `<image>.fetched`
  stamp) and held by no drive and no ADT server, of this POM2 or another
  (`mediaFileIsMounted`). The just-fetched image, one the guest has written, a mounted
  one and one with no stamp all stay.

## Bounds of a fetch

- `TnfsFetchLimits::deadlineSeconds` = **60 s**: not how long a large image takes, but
  how long a user stares at an unpainted window (the fetch runs before any GLFW window
  exists) before deciding POM2 has hung. Checked between operations and 64 KiB chunks,
  so an in-flight request can delay it: not an exact wall-clock cutoff.
- New downloads are capped at 32 MiB.
- `SIGINT` sets the abort flag (there is no UI to press cancel in); a second interrupt
  restores default termination.
- A failed or cancelled download publishes no partial image, logs the error and lets
  startup continue without that disk.

## Protocol points

[B] tnfs-protocol.md @ spectranet 5a82b42.

- **EAGAIN** (`0x07` + a 16-bit back-off in ms) is waited out and the request re-sent
  under a NEW sequence number: tnfsd replays its cached reply for a repeated one ([B]
  header section and error table; tnfsd/datagram.c:363). At most `kMaxEagainRetries`
  (8) times, each wait cut short by the abort flag or the deadline; a back-off over
  5 s is not waited out, the request fails with "try again".
- The MOUNT reply's "minimum retry time", which "clients must respect" ([B] MOUNT),
  floors every back-off and raises the UDP resend interval (capped at 10 s, [F]).
- **Over TCP, LSEEK's reply has a 4-byte position** when MOUNT announced a version
  above 1.0 ([B] § LSEEK; tnfsd always sends it). The framing waits for it: split into
  its own segment, it would be read as the next reply's header.

Tests: `tnfs_client`, `tnfs_client_hostile` (SplitLseek for the LSEEK case).
