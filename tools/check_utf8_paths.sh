#!/usr/bin/env bash
# check_utf8_paths.sh — no new file name crosses to the OS outside Utf8Path.h.
#
# POM2 holds every path as UTF-8 text and converts it at the OS boundary in
# ONE place (src/Utf8Path.h: pom2::fsPath, pom2::utf8, pom2::fopenUtf8,
# pom2::envPath). On Windows the narrow forms below go through the process's
# ANSI code page: `C:\Users\Jérôme\part5.bin` opens another name, or — MSVC's
# path::string() on a character the page lacks — throws. The libretro core
# runs in RetroArch's process and the host tools carry no manifest, so the
# code page is not ours to fix; the code is. The sweep of 2026-11-29 converted
# ~950 sites (DEV.md § Paths are UTF-8); this keeps it from rotting.
#
# Refused in first-party sources (src/, libretro/, third_party and stb out):
#   .string() / .generic_string()        a path to ANSI text   -> pom2::utf8(p)
#   fopen(                               a narrow open         -> pom2::fopenUtf8
#   std::filesystem::path(x) / fs::path(x) from text           -> pom2::fsPath(x)
#   a stream opened on `.c_str()`        a narrow open         -> pom2::fsPath(s)
#   getenv("HOME"|"USERPROFILE"|"APPDATA"|"LOCALAPPDATA"|"TEMP"|"TMP"|"XDG_…")
#                                        a path in ANSI        -> pom2::envPath
#   getenv("POM2_…_ROM"|"_PATH"|"_DIR"|"_FILE")
#                                        a path override       -> pom2::envUtf8
# And in src/ only (libretro/ still spells them out, ~100 sites):
#   u8path(                              throws on Windows on text that is
#                                        not UTF-8, with nothing to catch it
#                                                              -> pom2::fsPath
#   .u8string()                          can throw on Windows on a lone
#                                        surrogate (NTFS allows one)
#                                                              -> pom2::utf8
# A literal argument (`fs::path("roms")`, `fs::path()`) is ASCII by
# construction and passes. What a text scan cannot see — an implicit
# std::string -> path conversion (`fs::exists(str)`) — the sweep found with a
# compiler pass, and the Windows CI test `utf8_paths` exercises.
#
# Usage: tools/check_utf8_paths.sh [--self-test]
# POM2_UTF8_ROOT overrides the tree to scan (the self-test uses it).
set -euo pipefail
export LC_ALL=C

# file:pattern  reason — a line of FILE matching the extended regex PATTERN
# is accepted. Keep the reason: it is the only record of why.
ALLOW=$(cat <<'LIST'
src/Utf8Path.h:.                                   the helper itself
src/Utf8Args.h:.                                   the command-line helper
src/ResourcePaths.cpp:fs::path\(std::wstring       a wide string from GetModuleFileNameW
src/NativeFileDialog.cpp:path\(buffer\.data\(\)\)  a wide buffer from GetOpenFileNameW
libretro/archive_content.cpp:fs::path\(rawLeaf\)   MSVC only: the v1.2.3 core spelled it in ANSI; finds its old saves
src/SlotRomAsm.h:POM2_DUMP_SLOT_ROM                 a flag: only its presence is read
src/ChildProcess.cpp:POM2_HOST_LD_LIBRARY_PATH      POSIX AppImage: a library list passed on to the environment of a child, never opened
LIST
)

ROOT="${POM2_UTF8_ROOT:-$(cd "$(dirname "$0")/.." && pwd)}"

scan() {
    local dirs=()
    for d in src libretro; do [ -d "$ROOT/$d" ] && dirs+=("$ROOT/$d"); done
    [ ${#dirs[@]} -eq 0 ] && return 0
    find "${dirs[@]}" -type f \( -name '*.cpp' -o -name '*.h' -o -name '*.hpp' -o -name '*.mm' \) \
        -not -path '*/third_party/*' -not -name 'stb_*' | sort | while read -r file; do
        local rel="${file#$ROOT/}"
        # Comments are text, not calls: drop `//…` tails before matching.
        awk -v rel="$rel" '
        {
            line = $0
            sub(/\/\/.*$/, "", line)
            bad = ""
            if (line ~ /\.(generic_)?string\(\)/)                                 bad = "path::string() (use pom2::utf8)"
            else if (line ~ /(^|[^_A-Za-z0-9])fopen[ \t]*\(/)                      bad = "fopen (use pom2::fopenUtf8)"
            else if (line ~ /(std::filesystem::|fs::)path\([ \t]*[^ \t)"]/)        bad = "path(text) (use pom2::fsPath)"
            else if (line ~ /fstream[ \t]*[A-Za-z_0-9]*[ \t]*[({][^,(){}]*\.c_str\(\)/) bad = "stream on .c_str() (use pom2::fsPath)"
            else if (line ~ /getenv\("(HOME|USERPROFILE|APPDATA|LOCALAPPDATA|TEMP|TMP|TMPDIR|XDG_[A-Z_]*)"\)/) bad = "getenv of a path (use pom2::envPath)"
            else if (line ~ /getenv\("POM2_[A-Z0-9_]*_(ROM|PATH|DIR|FILE)"\)/)   bad = "getenv of a path override (use pom2::envUtf8)"
            else if (rel ~ /^src\// && line ~ /(^|[^_A-Za-z0-9])u8path[ \t]*\(/) bad = "u8path (use pom2::fsPath)"
            else if (rel ~ /^src\// && line ~ /\.u8string\(\)/)                 bad = "u8string() (use pom2::utf8)"
            if (bad != "") printf "%s:%d: %s\n\t%s\n", rel, NR, bad, $0
        }' "$file"
    done
}

allowed() {   # $1 = "rel:line: reason", $2 = source line
    local rel="${1%%:*}" src="$2" entry file pattern
    while read -r entry _; do
        [ -z "$entry" ] && continue
        file="${entry%%:*}"; pattern="${entry#*:}"
        if [ "$file" = "$rel" ] && printf '%s\n' "$src" | grep -Eq -- "$pattern"; then return 0; fi
    done <<< "$ALLOW"
    return 1
}

check() {
    local out fail=0 head src
    out=$(scan)
    while IFS= read -r head && IFS= read -r src; do
        if allowed "$head" "$src"; then continue; fi
        printf '%s\n%s\n' "$head" "$src"
        fail=1
    done <<< "$out"
    if [ "$fail" -ne 0 ]; then
        echo "check_utf8_paths: a path crosses to the OS outside src/Utf8Path.h (DEV.md § Paths are UTF-8)." >&2
        return 1
    fi
    echo "check_utf8_paths: passed"
}

self_test() {
    local tmp here
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' RETURN
    here="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
    mkdir -p "$tmp/src" "$tmp/libretro"
    run() { POM2_UTF8_ROOT="$tmp" bash "$here" >"$tmp/out" 2>&1; }
    printf 'std::ifstream f(pom2::fsPath(name), std::ios::binary);\nauto t = pom2::utf8(p);\nauto r = fs::path("roms") / fs::path();\n' > "$tmp/src/good.cpp"
    run || { cat "$tmp/out"; echo "self-test FAILED: converted code was refused"; exit 1; }
    echo '  ok: helper calls and literal paths pass'
    for bad in 'auto s = p.string();' 'auto s = p.filename().generic_string();' 'FILE* f = std::fopen(name.c_str(), "rb");' \
               'FILE* f = fopen(name, "rb");' 'FILE* f = ::fopen(name, "rb");' 'FILE* f = fopen (name, "rb");' \
               'auto q = std::filesystem::path(name) / "x";' \
               'std::ifstream in(name.c_str(), std::ios::binary);' 'const char* h = std::getenv("USERPROFILE");' \
               'const char* r = std::getenv("POM2_UNIDISK_ROM");'; do
        printf '%s\n' "$bad" > "$tmp/libretro/bad.cpp"
        if run; then echo "self-test FAILED: passed: $bad"; exit 1; fi
        grep -q 'libretro/bad.cpp:1:' "$tmp/out" || { cat "$tmp/out"; echo "self-test FAILED: not located: $bad"; exit 1; }
    done
    rm -f "$tmp/libretro/bad.cpp"
    for bad in 'auto p = std::filesystem::u8path(name);' 'auto p = fs::u8path (name);' 'auto t = p.filename().u8string();'; do
        printf '%s\n' "$bad" > "$tmp/src/bad.cpp"
        if run; then echo "self-test FAILED: passed: $bad"; exit 1; fi
        grep -q 'src/bad.cpp:1:' "$tmp/out" || { cat "$tmp/out"; echo "self-test FAILED: not located: $bad"; exit 1; }
    done
    rm -f "$tmp/src/bad.cpp"
    echo '  ok: each narrow form is refused, with its file and line'
    printf 'auto p = fs::u8path(name);\nauto t = p.u8string();\n' > "$tmp/libretro/later.cpp"
    run || { cat "$tmp/out"; echo "self-test FAILED: u8path in libretro/ was refused"; exit 1; }
    rm -f "$tmp/libretro/later.cpp"
    echo '  ok: u8path / u8string are refused in src/ only'
    printf '// p.string() in a comment, fopen( too\nint x = 1; // fs::path(name)\n' > "$tmp/src/c.cpp"
    run || { cat "$tmp/out"; echo "self-test FAILED: a comment was refused"; exit 1; }
    echo '  ok: comments are not calls'
    printf 'auto s = p.string();\n' > "$tmp/src/Utf8Path.h"
    run || { cat "$tmp/out"; echo "self-test FAILED: the allow-list was ignored"; exit 1; }
    echo '  ok: an allow-listed file passes'
    printf 'auto s = p.string();\n' > "$tmp/src/third_party_x.cpp"
    mkdir -p "$tmp/src/third_party"; mv "$tmp/src/third_party_x.cpp" "$tmp/src/third_party/x.cpp"
    run || { cat "$tmp/out"; echo "self-test FAILED: third_party was scanned"; exit 1; }
    echo '  ok: third-party code is not ours to convert'
    echo "check_utf8_paths: self-test passed"
}

if [ "${1:-}" = "--self-test" ]; then self_test; exit 0; fi
check
