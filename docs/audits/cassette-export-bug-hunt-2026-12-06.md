# Cassette export audit — 2026-12-06

The desktop deck, command-line tape export and SDK all reach
`CassetteDevice::saveRecording`. ACI and WAV share the filesystem commit
after encoding.

- **Reproduced with simultaneous ACI exports.** Two captures with different
  pulse data targeted one file. Both writers opened the same temporary
  name. One reported a missing file during the replacement because the
  other had already moved that name.
- **Reproduced for ACI and WAV.** A non-empty directory at the old
  `<destination>.pom2tmp` name blocked a save to a free destination.

Each export now uses the shared per-process, per-call temporary name
beside the resolved destination. The existing flush, close and atomic
replacement checks still run. The regression requires both simultaneous
saves to succeed, checks the entire published pulse stream against one
capture, checks temporary-file cleanup, and confirms that an occupied
legacy name is left intact in both formats.

All four cassette tests passed on macOS. The export regression also
passed ten consecutive runs.

The user guide describes replacement behavior. The developer guide also
corrects a stale claim about 24-bit PCM input. This audit concerns host
file I/O and does not rely on cassette hardware behavior.
