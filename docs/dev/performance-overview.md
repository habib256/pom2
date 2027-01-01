# Performance and profiling: where to start

Which tool measures a change to the hot path, and which page holds the measurements.

Files: `src/pom2_bench.cpp`, `packaging/raspberry/build_native_pi.sh`

Everything is in [PERFORMANCE.md](../PERFORMANCE.md): read it *before* touching the hot
path. It records what was tried, what it was worth and, for the items left alone, why.

| Question | Where |
|---|---|
| The deterministic subject, its FNV-1a hashes, the callgrind recipe | § 1 |
| PGO, the largest single lever, and its two silent traps (`packaging/raspberry/build_native_pi.sh --pgo`) | § 5 |
| Why `M6502::step()` has one epilogue and tests `interruptCycles` first (+2.46 % otherwise) | § 10 |

- **The bench's hashes are the contract**: an optimisation that moves one is a
  behaviour change, since the emulation is deterministic down to the cycle count.
  Determinism, not cycle-accuracy: the core is instruction-stepped, with
  sub-instruction cycle offsets only where a device needs them (docs/dev/cpu-6502.md § 6502 / 65C02 core).
- `pom2_headless`'s interactive mode is a telnet console and cannot be used for this.
- Hot spots: `DiskIICard::lssSync` + `DiskImage::getNextTransition` dominate any
  disk-active workload, `M6502::executeOpcode` and `Memory::advanceCycles` the rest.
  Profile with the drive spinning and without it, callgrind with `--auto=yes` for
  line-level attribution.
