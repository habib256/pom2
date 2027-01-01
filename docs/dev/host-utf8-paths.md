# UTF-8 paths (`Utf8Path.h`)

How does a path held as text become an OS path on each platform, what do the helpers guarantee, and how is a stray conversion found?

Files: `src/Utf8Path.h`, `src/Utf8Args.h`, `packaging/windows/POM2.manifest`, `tools/check_utf8_paths.sh`

The rule itself: [conventions](../conventions.md) (Host boundary). **Text is UTF-8 in every binary, on every platform;
it becomes an OS path in one place.**

| From → to | Helper | Windows | POSIX |
|---|---|---|---|
| UTF-8 text → OS path | `pom2::fsPath(text)` | UTF-8 → UTF-16, own decoder: never throws | `u8path`, identity |
| OS path → UTF-8 text | `pom2::utf8(path)` | UTF-16 → UTF-8, own encoder: never throws | `u8string()`, identity |
| another program's name → UTF-8 | `pom2::utf8OrWindows1252(bytes)` | same on every host | same |
| `FILE*` | `pom2::fopenUtf8(text, mode)` | `_wfsopen(…, _SH_DENYNO)` (fopen's sharing) | `fopen` |
| environment | `pom2::envPath(name)` / `envUtf8` | `_wgetenv` | `getenv` |
| `argv` | `pom2::Utf8Args` (`Utf8Args.h`), first line of every `main` | `GetCommandLineW` + `CommandLineToArgvW` → UTF-8 through `pom2::utf8` (`WideCharToMultiByte` would turn a lone surrogate into U+FFFD) | untouched |

A stream opens on the `std::filesystem::path` (`std::ifstream in(pom2::fsPath(s))`): MSVC and libstdc++ (MinGW, `_wfopen`
behind `basic_filebuf::open(const wchar_t*)`) both open a path through the wide API. A `generic` form in the libretro core
is `genericUtf8` (`libretro/disk_storage.cpp`): `pom2::utf8` with `/` separators.

Long paths (> 260) are not part of the contract.

## Nothing here throws

On Windows `std::filesystem::u8path` throws on bytes that are not UTF-8 (MSVC and libstdc++), and `u8string()` on a lone
surrogate; on the UI thread that is `std::terminate`. Such bytes do arrive: cc65 and ACME write a source file's name as
their C runtime got it, the ANSI code page ("D\xE9mo.s"); an `.m3u` may be saved in ANSI; a setting may be hand-edited.

- On Windows `fsPath` reads a byte that is no part of a well-formed sequence as Windows-1252. A surrogate spelt in three
  bytes is that surrogate again, and `utf8` writes a lone surrogate (an NTFS name may hold one) that way, so the two
  round-trip every name the system holds.
- The three readers of tool files (`DebuggerSourceMap`, `Cc65DebugInfo`, `AcmeReport`) make a name UTF-8 where it enters,
  with `utf8OrWindows1252`. [F]: 1252 is a guess, right on Western systems; on another code page the name is wrong but
  valid, and the Source pane falls back to the report's text.
- Recorded session paths and the AI server's paths are refused when they are not UTF-8 (`wellFormedUtf8`); archive members
  are made portable first (`safeName`, `hostSafeLeaf`).

## Why not the manifest alone

`POM2.manifest` sets the process code page to UTF-8 (`activeCodePage`, Windows 10 1903+) for POM2.exe only. The libretro
core is a DLL in RetroArch's process, with RetroArch's code page; the host tools, `pom2_headless`, `pom2_corpus` and the
tests carry no manifest; older Windows ignore the setting. Through a legacy page (1252 on a Western system) `Ж` or `日本`
become `?`, and MSVC's `path::string()` throws on them. The manifest stays for third-party code POM2 does not control
(GLFW's drop callback and ImGui are UTF-8 already). A manifest per target for the arguments would need a resource step
under MSVC and MinGW alike and would still fail on pre-1903 systems.

**Third-party openers**: stb_image / stb_image_write are compiled with `STBI_WINDOWS_UTF8` / `STBIW_WINDOWS_UTF8` at each
`*_IMPLEMENTATION` site (they convert to UTF-16, up to 1023 characters); miniaudio decoders open through
`ma_decoder_init_file_w` on Windows. The 7z and zip readers take bytes, not names.

**Deliberately left**: POSIX-only branches calling `::open`, `::stat`, `::access`, `opendir` (identity there);
`CreateFileA` in `SerialPort.cpp` (a COM device name, ASCII by construction); `archive_content.cpp`'s MSVC-only
`fs::path(rawLeaf)`, which rebuilds the ANSI spelling the v1.2.3 core gave its unpacked files so their saves are found.

## Guard, sweep, proof

- **Guard**: `tools/check_utf8_paths.sh` (Linux CI job, `--self-test`), over `src/` and `libretro/` alike, refuses outside
  an explicit allow-list: `.string()`, `fopen(`, `fs::path(text)`, a stream on `.c_str()`, `getenv` of a path variable or
  of a `POM2_…_ROM/_PATH/_DIR/_FILE` override, a direct `u8path(`, `.u8string()` or `.generic_u8string()`.
- **Repeating the full sweep.** A text search cannot see `fs::exists(str)`, `dir / str` or `const fs::path p = str`
  (implicit conversions). Compile every translation unit `-fsyntax-only` against a copy of libc++'s
  `<__filesystem/path.h>` whose path constructors refuse `std::string`, `std::string_view` and `char*` (and mark `string()`
  and the `string_type&&` overloads deprecated), and a `<fstream>` whose narrow constructors and `open` are deprecated, put
  first on the include path: every error and warning in first-party code is a site (the first sweep: ~950 in 118 files). Read Windows-only and browser-only
  branches by hand.
- **Proof**: `utf8_paths` (portable, `foreignBytes` included; the Windows CI job runs it under the runner's own ANSI page)
  and `pom2_libretro_utf8` (the real core through ctypes).
