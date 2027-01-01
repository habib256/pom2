# Package payload: the manifest, its parsers and its guards

How `packaging/bundle.manifest` decides what ships, how each packager reads it, and which guard catches what.

Files: `packaging/bundle.manifest`, `packaging/stage_data.sh`, `packaging/check_package_payload.sh`, `packaging/package_docs.cmake`, `tools/check_package_docs.sh`, `tools/check_workflow_pins.sh`, `tools/package_libretro.py`, `tools/check_libretro_package.py`, `CMakeLists.txt`

What ships and the rules are in [distribution](../distribution.md#package-payload).
The ROM download that replaces the firmware a package does not carry:
[first-launch ROM offer](packaging-rom-offer.md).

## The manifest

Format: `<kind> <source> [<destination>]`.

| kind | meaning |
|---|---|
| `dir`  | copy the whole tree (`roms/floppy_samples`, `fonts`) |
| `file` | copy one file, optionally renaming (`packaging/roms_README.txt roms/README.txt`) |
| `lazy` | a desktop file that the browser build fetches on first use instead of preloading it |
| `wasm` | browser build ONLY — never in a desktop package |
| `deny` | must NEVER appear in any package; the guard asserts it |
| `denyglob` | same, by file-name pattern, *inside* a copied `dir` |

- **No firmware on the desktop** (2026-10-29): `roms/` holds only
  `floppy_samples/`, `printer_samples/` and the README, and
  `stage_data.sh --verify` fails any other file there. The //c and //e ROMs
  (`apple2c-32Kv0.rom`, `apple2e.rom`, `apple2e_char.rom`,
  `mouse_341-0270-c.bin`) are `wasm` entries, for the browser alone.
- **A `dir` entry copies the working tree, not what git tracks**: an archive lying
  in `roms/` would ship in a local build while CI, from a clean checkout, shows
  nothing. Hence `denyglob`.
- **`deny` and `denyglob` are applied by all three parsers** — the `install()`
  rules, the emcc preload and `stage()` — as well as by `--verify`, to directories
  as well as files, at any depth. A `denyglob` ignores case (`foo.ZIP/` is caught);
  a `deny` name is matched exactly.

### Disks

The `bundled_disks/` `file` entries (nine disks, the README and SHA256SUMS) ship on
desktop and in the browser. The one `lazy` entry (A2FILECMD ProDOS XL) ships on
desktop and is fetched by the browser on first use (`Module.pom2LazyDisks`).
Personal media libraries are excluded.

`wasm floppyemu` is a browser-only media folder, not the default boot source:
`wasm/shell.html` selects `iic-pal` and `bundled_disks/DIX-fix.po` unless URL
parameters override them. Both that entry and `floppyemu/` hold `DIX-fix.po`, not
upstream's DIX: its v1.0 and v1.1 both jump into empty RAM when RETURN is pressed at the menu before an arrow key.

## The consumers

- **CMake** parses it near the top of `CMakeLists.txt` into `POM2_BUNDLE_DIRS` /
  `POM2_BUNDLE_FILES` / `POM2_BUNDLE_WASM`, then derives *both* the `install()`
  rules (so the AppImage, staged with `cmake --install`, and the `.deb` inherit it)
  and the WASM `--preload-file` list. Load-bearing:
  - `file(STRINGS)` needs **`ENCODING UTF-8`**: it otherwise treats a multi-byte
    character as binary and *splits the line*, handing back the tail of a prose
    comment as an entry.
  - The comment is stripped with `FIND`/`SUBSTRING`, not a regex: CMake's `.` does
    not match the bytes of a multi-byte character, so `#.*$` stops at the first
    em-dash.
  - `install(DIRECTORY)`'s `PATTERN` is a case-sensitive name glob, so
    `pom2_glob_to_ci_regex` turns each `denyglob` into a REGEX with a `[aA]` class
    per letter.
  - The WASM link emits both the file form and the directory form (`<glob>/*`) of
    each `denyglob`, since emcc's `--exclude-file` is fnmatch on file paths. emsdk
    6.0.8 also tests directories against the patterns, so there the directory form
    is redundant; it stays for a packager that walks files only.
- **`packaging/stage_data.sh <dest>`** stages the same list for the packagers that
  do not go through `cmake --install`: the macOS `.app` and the Windows `.zip`
  (which calls it through Git Bash).
- The SDK install rules (`libpom2_core.a`, `include/pom2/`, the CMake package) carry
  `EXCLUDE_FROM_ALL`: a `COMPONENT` does not keep files out of a plain
  `cmake --install`, which every packager runs. Pinned by `sdk_component_excluded`,
  which reads the generated `cmake_install.cmake` back.

## The guards

| Guard | What it proves |
|---|---|
| `stage_data.sh --verify <dest>` | run by the six release packaging jobs against their staged trees. Both failures it catches are silent: a missing font drops the UI to ImGui's bitmap face with blank icon boxes, and a leaked `disks_5.4/` turns a 6 MB download into a 200 MB one carrying media that is not ours to redistribute. Fails a payload directory that holds only notes (README/LICENSE-class files) |
| ctest `bundle_manifest` (`--self-test`) | stages into a temp dir, verifies, then plants a deny-listed folder and other leaks and requires the verifier to *reject* them: a guard that always passes reads as a guarantee. Also asserts both spellings of the WASM excludes |
| ctest `bundle_manifest_install` (`packaging/check_package_payload.sh <build>`) | runs the other two parsers for real, see below |

`--self-test` plants files in the source tree's `roms/`, so its cleanup is armed
before they are created.

`bundle_manifest_install`: the configure dumps what it parsed to
`<build>/bundle_manifest.parsed` — the six kinds, the emcc exclude patterns
(`POM2_WASM_EXCLUDES`, computed outside the EMSCRIPTEN block for exactly this) and
`POM2_DATADIR` — and the script

1. compares the kinds with `stage_data.sh --list parsed`;
2. plants a control file and three leaks under `roms/` (`.pom2-paytest-*`: a
   differently-cased archive, an archive-named folder, a denied folder nested
   inside), runs `cmake --install` into a temp prefix and `--verify`s it;
3. runs the patterns through Emscripten's `tools/file_packager.py` `add()`, imported
   via `em-config EMSCRIPTEN_ROOT`, or a copy of emsdk 6.0.8's walk when there is no
   Emscripten (the CI Linux runner), with a no-pattern negative control.

It shares `RESOURCE_LOCK source_payload` with `bundle_manifest`, which plants too.

`tools/check_workflow_pins.sh` scans every workflow and composite action (`*.yml`
and `*.yaml`, a composite's own `uses:` lines included) and matches images anywhere
on a line, since an image is often a key's *value* (`image:`, `BUILDER_IMAGE:`, as in `release.yml`).

## The documentation a package carries

| Package | Ships |
|---|---|
| Desktop | `README.md`, `THIRD-PARTY.md`, `LICENSE` |
| Web zip | the two notices |
| Libretro zip | its own README with the two notices; `doc/pom2/` also holds `libretro.h` (the API header the core is built against) and `SHA256SUMS` (the checksums of every other member), which are not documentation |

Nothing else (owner, 2026-12-04 and 2026-12-05): no `CHANGELOG.md`, `DEV.md`,
`TODO.md` (3 MB of text in every AppImage and .deb, 1.7 MB in the Windows zip),
`docs/`, `libretro/` or `tests/`; the README links to GitHub, the notices
are the licences'. `pic/` ships as application data, but not where the README sits
on Linux or macOS, so its relative image links would not resolve there.

- **The Markdown links to the repository, not to the tree.**
  `packaging/package_docs.cmake` writes the copies the packagers take: a relative
  link target, with or without an anchor, becomes
  `https://github.com/habib256/pom2/blob/v<version>/…`, and an image's the
  `raw.githubusercontent.com` form, on the release's own tag so the page matches the
  binary. Absolute links and same-file anchors are untouched; the files in the
  repository keep the relative form, which GitHub and a checkout resolve.
- The rewrite is a regular expression, blind to code spans: a link-shaped example
  written in backticks is rewritten too, and the guard then names it as a link to a
  path not in the tree.
- One script for the three packagers, as `cmake -P` is the tool all of them have: the
  `install()` rules take `build/generated/package_docs/` (target
  `pom2_package_docs`), `package_windows_release.bat` and
  `package_macos_release.sh` run it themselves.
- `tools/check_package_docs.sh` (ctest `package_docs`, and a CI step before the
  build) refuses a relative link left in a written file, a rewritten link whose path
  is not in the tree, a packager that copies a root Markdown file directly, and one
  that ships `CHANGELOG.md`, `DEV.md` or `TODO.md`. `--self-test` carries the
  negative controls.
- `tools/check_libretro_package.py` checks that the notices are there, the
  compatibility audit is not, the checksums list exactly the other members and no
  link in its Markdown is relative.

## Related build-tree traps

- The directory-wide sweeps of `tests/CMakeLists.txt` (SKIP_RETURN_CODE 77,
  `POM2_MEDIA_WRITE_DEFAULT=protected`, the TIMEOUT floor) must be the last thing in
  the file, under their banner: an `add_test` after them runs with media writable and
  its own timeout. `test_property_sweep` reads the generated `CTestTestfile.cmake`
  back.
- `coverage.sh --update` never lowers the floor without `--lower`;
  `check_file_sizes.sh` scans `src/`, `tests/`, `include/`, `examples/` and
  `libretro/`, every first-party extension.
