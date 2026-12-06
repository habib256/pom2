# Settings persistence audit — 2026-12-06

The audit followed `Settings::load` at desktop startup and `Settings::save`
through encoding, recovery and publication. Losing this file affects the
machine profile, mounted-media paths, interface preferences and other
settings restored on the next launch.

## Reproduced defects

- **A save could publish an unreadable configuration.** A string of
  backslashes fits in memory below 4 MiB but doubles in size when escaped.
  The writer reported success for an encoded file of 4 MiB plus one byte,
  which the reader would refuse on the next launch. Saves now enforce the
  reader's limit on the complete encoded file before touching the destination.
- **Recovery could replace an earlier backup.** A refused settings file was
  moved to a name with one-second timestamp precision. The test occupied the
  destination before saving and reproduced the overwrite. Recovery now
  moves to a free name without replacing an existing entry and retries
  with a numeric suffix.

`settings_roundtrip` checks the exact encoded limit, keeps the readable file
after a refused save and checks the contents of the pre-existing recovery
copies. The shared new-file publisher still syncs generated file contents
before its exclusive move. Recovery uses the move directly so it can also
preserve a file that cannot be opened for reading.

`settings_roundtrip`, `snapshot_io_smoke` and `disk_tools_smoke` passed on
macOS.
