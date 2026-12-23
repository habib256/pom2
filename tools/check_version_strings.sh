#!/usr/bin/env bash
# check_version_strings.sh — the prose that cannot #include Version.h agrees
# with CMakeLists.txt's `project(pom2_imgui VERSION x.y.z)`.
#
# Compiled code reads the version from the generated header, and release.yml
# refuses a tag that differs from PROJECT_VERSION. Nothing checked the rest,
# which CLAUDE.md § Version string locations lists as "manual": vcpkg.json sat
# at "0.8" through three releases, and README carries the version in every
# package filename a user copies. So, for version V:
#   · vcpkg.json            "version-string": "V"
#   · libretro/pom2_libretro.info  display_version = "V"
#   · CLAUDE.md             Current release: **vV**
#   · README.md             the title if it has one (`POM2 vV`), the What's
#                           new line, every package filename
#                           (`POM2-vV-…`, `POM2-<Platform>-vV.…`) and the
#                           `git tag vV` example;
#   · docs/releases/        vV.md or vMAJOR.MINOR.md exists — otherwise the
#                           GitHub Release body silently falls back to a
#                           generated commit list. Those notes also carry the
#                           first-launch warning: since 2026-11-02 they are the
#                           only place a downloader finds the macOS and Windows
#                           steps, `xattr` included, and the README links there.
#                           Drop this check once the packages are signed.
# A future version named in prose ("ships since v0.9.4") is NOT checked: only
# the shapes above claim to BE the current release.
#
# Usage: tools/check_version_strings.sh [--self-test]
# POM2_VERSION_ROOT overrides the tree to check (the self-test uses it).
set -euo pipefail
# Byte-wise: README starts with an emoji, and a UTF-8 locale on macOS makes
# sed give up on it silently.
export LC_ALL=C

self_test() {
    local tmp here
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' RETURN
    here="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
    notes() {  # release notes that pass
        printf '> [!WARNING]\n> **Open Anyway**\n> xattr -dr com.apple.quarantine /Applications/POM2.app\n> **Run anyway**\n'
    }
    mk() {  # a consistent tree at version $1
        rm -rf "$tmp/t"; mkdir -p "$tmp/t/docs/releases"
        printf 'project(pom2_imgui VERSION %s LANGUAGES CXX)\n' "$1" > "$tmp/t/CMakeLists.txt"
        printf '{\n  "version-string": "%s"\n}\n' "$1" > "$tmp/t/vcpkg.json"
        printf 'Current release: **v%s**. Single source\n' "$1" > "$tmp/t/CLAUDE.md"
        printf '<div align="center">\n\n# \xf0\x9f\x8d\x8f POM2 v%s \xe2\x80\x94 Apple II Emulator\n| `POM2-v%s-x86_64.AppImage` |\n| `POM2-macOS-v%s.dmg` |\ngit tag v%s && git push\nships since v9.9.9\n> **v%s:** [What'"'"'s new](docs/releases/v%s.md)\n' \
            "$1" "$1" "$1" "$1" "$1" "$1" > "$tmp/t/README.md"
        notes > "$tmp/t/docs/releases/v$1.md"
    }
    expect() {  # expect <0|1> <label>
        local rc=0
        POM2_VERSION_ROOT="$tmp/t" bash "$here" > "$tmp/out" 2>&1 || rc=$?
        if { [ "$1" = 0 ] && [ "$rc" != 0 ]; } || { [ "$1" = 1 ] && [ "$rc" = 0 ]; }; then
            echo "self-test FAILED: $2 (exit $rc)"; cat "$tmp/out"; exit 1
        fi
        echo "  ok: $2"
    }
    mk 1.2.3; expect 0 "a consistent tree passes (a future version in prose is ignored)"
    mk 1.2.3; sed -i.bak 's/1.2.3/1.2.2/' "$tmp/t/vcpkg.json"; expect 1 "stale vcpkg.json"
    mk 1.2.3; sed -i.bak 's/v1.2.3/v1.2.2/' "$tmp/t/CLAUDE.md"; expect 1 "stale CLAUDE.md"
    mk 1.2.3; sed -i.bak '/^# /s/v1.2.3/v1.2.2/' "$tmp/t/README.md"; expect 1 "stale README title"
    mk 1.2.3; sed -i.bak 's/POM2-macOS-v1.2.3/POM2-macOS-v1.2.2/' "$tmp/t/README.md"; expect 1 "one stale package filename"
    mk 1.2.3; sed -i.bak 's/git tag v1.2.3/git tag v1.2.2/' "$tmp/t/README.md"; expect 1 "stale tag example"
    mk 1.2.3; sed -i.bak 's|docs/releases/v1.2.3.md|docs/releases/v1.2.2.md|' "$tmp/t/README.md"; expect 1 "stale What's new link"
    mk 1.2.3; rm "$tmp/t/docs/releases/v1.2.3.md"; expect 1 "missing release notes"
    mk 1.2.3; rm "$tmp/t/docs/releases/v1.2.3.md"; notes > "$tmp/t/docs/releases/v1.2.md"
    expect 0 "vMAJOR.MINOR.md release notes are accepted"
    mk 1.2.3; sed -i.bak '/xattr/d' "$tmp/t/docs/releases/v1.2.3.md"; expect 1 "release notes without the xattr command"
    mk 1.2.3; sed -i.bak '/Open Anyway/d' "$tmp/t/docs/releases/v1.2.3.md"; expect 1 "release notes without the macOS steps"
    mk 1.2.3; sed -i.bak '/Run anyway/d' "$tmp/t/docs/releases/v1.2.3.md"; expect 1 "release notes without the Windows steps"
    mk 1.2.3; sed -i.bak '/WARNING/d' "$tmp/t/docs/releases/v1.2.3.md"; expect 1 "release notes without the warning block"
    mk 1.2.3; rm "$tmp/t/docs/releases/v1.2.3.md"; notes > "$tmp/t/docs/releases/v1.2.md"; : > "$tmp/t/docs/releases/v1.2.3.md"
    expect 1 "the file the publish job tries first is the one checked"
    mk 1.2.3; rm "$tmp/t/CLAUDE.md"; expect 1 "a missing file is a failure, not a pass"
    echo "check_version_strings: self-test passed"
}

if [ "${1:-}" = "--self-test" ]; then self_test; exit 0; fi

ROOT=${POM2_VERSION_ROOT:-"$(cd "$(dirname "$0")/.." && pwd)"}
cd "$ROOT"

V=$(sed -n 's/^project(pom2_imgui VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
if [ -z "$V" ]; then
    echo "check_version_strings: cannot read project(VERSION) from CMakeLists.txt" >&2
    exit 2
fi
for f in vcpkg.json CLAUDE.md README.md; do
    [ -f "$f" ] || { echo "check_version_strings: $f is missing" >&2; exit 2; }
done

bad=0
mismatch() { echo "STALE  $1: says $2, CMakeLists.txt says $V"; bad=1; }

got=$(sed -n 's/.*"version-string"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' vcpkg.json)
[ "$got" = "$V" ] || mismatch vcpkg.json "${got:-nothing}"
# The libretro core's info file: its display_version is what RetroArch and
# the buildbot show (checked when the file exists; the self-test tree has none).
if [ -f libretro/pom2_libretro.info ]; then
    got=$(sed -n 's/^display_version[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' libretro/pom2_libretro.info)
    [ "$got" = "$V" ] || mismatch libretro/pom2_libretro.info "${got:-nothing}"
    # Its firmware list: firmware_count must name every entry, and no entry
    # may be required — RetroArch has no "any one of several" (core_info.c
    # reads firmwareN_opt per file), and the Automatic machine runs with the
    # ROMs of ANY one machine, so a required //e ROM refused a ][+ or //c set.
    count=$(sed -n 's/^firmware_count[[:space:]]*=[[:space:]]*"\{0,1\}\([0-9]*\)"\{0,1\}.*/\1/p' libretro/pom2_libretro.info)
    paths=$(grep -c '^firmware[0-9]*_path[[:space:]]*=' libretro/pom2_libretro.info || true)
    opts=$(grep -c '^firmware[0-9]*_opt[[:space:]]*=[[:space:]]*"true"' libretro/pom2_libretro.info || true)
    if [ "${count:-0}" != "$paths" ] || [ "$paths" != "$opts" ]; then
        echo "STALE  libretro/pom2_libretro.info: firmware_count ${count:-none}, $paths paths, $opts optional (all must agree)"
        bad=1
    fi
fi

got=$(sed -n 's/.*Current release: \*\*v\([0-9.]*\)\*\*.*/\1/p' CLAUDE.md)
[ "$got" = "$V" ] || mismatch CLAUDE.md "${got:-nothing}"

# The first Markdown heading, wherever it sits (an HTML block may precede it).
got=$(grep -m1 '^# ' README.md | sed -n 's/.*POM2 v\([0-9.]*[0-9]\).*/\1/p' || true)
# The title may carry no version (the page presents the program, 2026-12-13);
# the What's new line then must be there, and it is checked below.
[ -z "$got" ] || [ "$got" = "$V" ] || mismatch "README.md title" "$got"
grep -qE "^> \*\*v[0-9.]+:\*\* \[What's new\]" README.md ||
    [ -n "$got" ] || mismatch "README.md What's new line" "nothing"

while IFS= read -r hit; do
    [ -n "$hit" ] || continue
    ver=${hit##*v}
    [ "$ver" = "$V" ] || mismatch "README.md ($hit)" "$ver"
done < <(grep -oE 'POM2-([A-Za-z]+-)?v[0-9]+(\.[0-9]+)+|git tag v[0-9]+(\.[0-9]+)+' README.md \
         | sed 's/\.$//' || true)

MM=$(printf '%s' "$V" | cut -d. -f1-2)
# The "What's new" banner under the title: its label and its link both name
# the current release (a bump that missed it kept linking the old notes).
while IFS= read -r hit; do
    [ -n "$hit" ] || continue
    ver=$(printf '%s' "$hit" | sed -n 's/.*docs\/releases\/v\([0-9.]*[0-9]\)\.md.*/\1/p')
    lab=$(printf '%s' "$hit" | sed -n 's/^> \*\*v\([0-9.]*[0-9]\):.*/\1/p')
    { [ "$ver" = "$V" ] || [ "$ver" = "$MM" ]; } || mismatch "README.md What's new link" "${ver:-nothing}"
    [ "$lab" = "$V" ] || mismatch "README.md What's new label" "${lab:-nothing}"
done < <(grep -E "^> \*\*v[0-9.]+:\*\* \[What's new\]" README.md || true)
if [ ! -f "docs/releases/v$V.md" ] && [ ! -f "docs/releases/v$MM.md" ]; then
    echo "MISSING docs/releases/v$V.md (or v$MM.md) — the Release body would be a generated commit list"
    bad=1
else
    # The publish job uses the first hit, so that is the file to check.
    NOTES="docs/releases/v$V.md"
    [ -f "$NOTES" ] || NOTES="docs/releases/v$MM.md"
    for want in '[!WARNING]' 'Open Anyway' \
                'xattr -dr com.apple.quarantine /Applications/POM2.app' 'Run anyway'; do
        grep -qF -- "$want" "$NOTES" || {
            echo "MISSING in $NOTES: $want — the first-launch warning (copy it from the previous notes)"
            bad=1
        }
    done
fi

if [ "$bad" != 0 ]; then
    echo "check_version_strings: FAILED (see CLAUDE.md § Version string locations)"
    exit 1
fi
echo "check_version_strings: passed (v$V)"
