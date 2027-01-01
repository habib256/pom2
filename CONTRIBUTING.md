# Contributing to POM2

Thanks for looking. POM2 is a cycle-accurate Apple II emulator, and most of
what follows exists to keep it that way.

## Build and test

The full-suite commands below target Linux/macOS. Windows uses the
[portable-test recipe](docs/USER-GUIDE.md#build-from-source).

```bash
./setup_imgui.sh                              # once: dependencies + pinned Dear ImGui
python3 tools/fetch_test_media.py             # once: ROMs + test disks (archive.org)
cmake -S . -B build -DPOM2_ENABLE_TESTS=ON
cmake --build build -j3
ctest --test-dir build --parallel 2 --output-on-failure
```

`cmake --build build --target probes --parallel 3` builds the eyeball tools
that are deliberately not CTest tests, independently of the chosen generator.
The WebAssembly build is `./build_wasm.sh`.

Run `bash tools/check_portable_modules.sh` to reproduce the standalone CI job
after fetching Dear ImGui with `tools/fetch_imgui_pinned.sh`. It builds and
tests Kiosk with and without ImGui and Disk Commander with ImGui in separate
build directories. These checks require neither the emulator nor ROMs.

The [CI workflow](.github/workflows/ci.yml) runs full native suites on Linux
and macOS, a portable core subset on Windows, software-GL checks and a Chrome
persistence/session smoke test for WebAssembly. Coverage and scheduled/manual
sanitizers have their own jobs. Platform subsets and job registration do not
establish that a particular revision passed; record the actual run when citing
results. Packaging checks belong to the separate release workflow.
A job that GitHub cancels because no hosted runner picked it up (no step run,
annotation "not acquired by Runner" — the macOS arm64 pool runs short) is
rerun automatically, at most twice, by
[`rerun-unacquired.yml`](.github/workflows/rerun-unacquired.yml); a real
failure never is.

## Before you open a pull request

- **The whole suite passes** (on Windows, the portable subset; CI runs the
  rest), and a change that fixes a defect comes with a
  test that fails without it. Check that it does: put the old line back and
  watch the test fail. A test that cannot fail is the defect this project
  keeps finding in its own guards.
- **The text guards pass** — CI runs them, and so can you:
  `tools/check_file_sizes.sh`, `tools/check_version_strings.sh`,
  `tools/check_settings_keys.sh`, `tools/check_doc_refs.sh`,
  `tools/check_workflow_pins.sh`, `tools/check_coordinator_locks.sh`,
  `tools/check_includes.sh`, `tools/check_utf8_paths.sh`,
  `tools/check_package_docs.sh`, `tools/check_release_test_deps.sh`,
  `tools/check_doc_sizes.sh`
  (none needs a build tree).
  Run `tools/check_doc_refs.sh --self-test` after changing Markdown checks.
  The checker skips links in code spans, fences and HTML comments. For local
  links, use angle brackets around paths with spaces or URL-encode them.
  Encode a literal filename `#` as `%23` to distinguish it from an anchor.
- **The emulation did not move by accident.** `ctest -R bench_identity`
  compares `pom2_bench`'s cycle counts and RAM hashes with
  `tests/bench_golden.txt`. A change *meant* to alter emulation regenerates
  the golden (`tools/check_bench_identity.sh build/pom2_bench --update`) and
  says which fix did it.
- **The silicon is the reference, not MAME.** Every hardware claim carries its
  grade [A] to [F] and its source (CLAUDE.md § Conventions); a MAME citation is
  [D] and names its revision.

## Conventions

`CLAUDE.md` states the rules in short and
[docs/conventions.md](docs/conventions.md) in full. The ones people trip on:

- one concern per `.cpp/.h` pair; the size ratchet refuses growth of the
  large files past their ceiling in `tools/file_size_budget.txt`: lower one
  freely, raise one only with a written reason there;
- reach emulated state through `controller->lockState()`, and never hold that
  lock across file I/O (mount, eject and flush have two-phase forms);
- CPU-to-audio/UI events carry an emulated-cycle stamp, never wall-clock;
- every long-lived thread goes through `pom2::guardedThread`;
- documentation is written in English.

`DEV.md` holds the why behind each subsystem. `TODO.md` indexes open work in
`docs/backlog/` and the scope decisions in `docs/decisions/project-scope.md`.
Check them before starting something large: some subsystems are deliberately
frozen, which an issue naming a need or a program can reopen.
The [documentation index](docs/README.md) separates current reference pages,
planning and dated evidence. When behavior changes, update the user guide and
its technical/domain entry together, including integrated help when affected.
Keep release notes and historical audit measurements tied to their original
version/run; an old successful run is not proof for a new candidate.

## Reporting bugs

Use the issue template. Security problems go through `SECURITY.md`, not the
issue tracker.
