# Coverage floor, skipped tests and probes

How coverage is measured and ratcheted, when a test may report "skipped", and what the manual probes are.

Files: `tools/coverage.sh`, `tools/coverage_floor.txt`, `tests/CMakeLists.txt`, `tests/ProbeOutDir.h`, `tests/TestTempPath.h`, `.github/workflows/ci.yml`

The rules (both coverage ratchets, test-name inventory, `probes`, `--out` order) are in [conventions](../conventions.md).

## Coverage

```
tools/coverage.sh              # measure, report, check the floor
tools/coverage.sh --update     # raise the floor to this run (never lowers it)
tools/coverage.sh --update --lower   # record a LOWER floor, deliberately
tools/coverage.sh --html DIR   # browsable per-line report
```

- Measure before calling a subsystem untested: reading the tree named `TnfsClient`,
  `FujiNetNetDevice` and `FloppyEmuDevice`, and all three had test suites.
- clang **source-based** coverage: regions, not gcov lines, so a half-taken
  `a && b` shows.
- The denominator is **the code the tests link**, not the whole program: the
  ImGui frontend would put ~15 000 unreachable lines in it and make the floor a
  measure of how much UI exists.
- The floor is recorded half a point below the measurement: two runs of the same
  tree differ by ~0.1 %, and a ratchet that fails on noise is one somebody
  switches off. First measurement 78.90 %.
- `pom2_core_sdk_consumer` is excluded: it links a separate project against the
  installed archive with plain flags, which cannot work against an instrumented
  one, and it measures the export contract rather than POM2's code.

## A skipped test says SKIPPED

**77 means skipped; every other non-zero value means failed.** Applied as a
directory-wide sweep over the `TESTS` directory property at the end of
`tests/CMakeLists.txt`, so a new `add_test()` cannot forget it. A missing ROM or
fixture that returns 0 is a green test that verified nothing.

- **`return 77` belongs on the "does the fixture exist" gate, never below it.**
  A ROM that fails to load, an EPROM that does not parse or a `.2mg` that will
  not mount is a FAIL (`liron_boot35`, `smartport_bus_handshake`,
  `iicplus_boot35`).
- `ci.yml` asserts a floor of **300** declared tests, because tests gated by
  `if(EXISTS)` (the download-gated Klaus/zexall oracles) deregister in silence.
- About 70 test files open `roms/`: the suite does depend on machine ROM dumps.
- `cpu_cycle_count` fails without relying on `assert()`.
- `POM2_HAVE_SLIRP` is defined on `pom2_core` and `pom2_core_test` too, so the
  tests and the SDK compile the backend that ships rather than its stub.
- Temporary files go through `tests/TestTempPath.h` and ports are free ones
  picked at run time: no fixed `/tmp` name or port.

> **Naming.** ~27 source comments pin a test by its *file* name
> (`prodos_volume_smoke_test`, `vbl_smoke_test`, `storage_coordinator_test`…).
> `add_test(NAME ...)` drops the `_test` suffix, so those do **not** resolve with
> `ctest -R`: strip the suffix, or run `ctest -N | grep <stem>`.

## Probes

`make probes` builds the `EXCLUDE_FROM_ALL` tools of `tests/`
(`POM2_PROBE_TARGETS`, near the end of `tests/CMakeLists.txt`; configure prints
how many). They are outside ctest because they assert nothing reproducible, some
need media that is not in the tree and a few take minutes. They are added through
`if(TARGET)`, so a probe gated on a missing dependency drops out instead of
failing configuration.

**A harness that cannot boot the media it is pointed at reports a hardware
conclusion.** Check the harness's own wiring first:

- `pom2_headless` loads `loadBootRom13` / `loadLssRom13`, as `SlotCardFactory`
  does, when they are in `roms/` (the boot PROM is `disk2_13.rom`): without them DOS 3.1/3.2 media cannot boot. It
  pokes `PC = $C600` only when the ROM's own reset vector shows no autostart; an
  Autostart ROM neither needs nor wants it.
- `disk_boot_smoke` (the PROM-driven DOS 3.3 + ProDOS boot test) latches page `$08`
  at the PROM's `JMP $0801` handover, stepping one instruction at a time. A looser condition compares the page
  2.1 M cycles late, after DOS has booted and run HELLO, or triggers on the PROM's own `JSR $FF58` slot
  detect.
- A `MockingboardCard` needs `setCpu()`, so it is constructed *after* the CPU
  (`tests/madef_phase_probe.cpp`). A 6522 syncs lazily off the CPU's cycle
  counter; without one every sync returns early, T1 never expires, no IRQ is
  raised and the program waits for ever.
- `dix_menu_raster_probe` tests the extension case-insensitively: a
  `DOS13SEC.DSK` must not take the SmartPort branch.
