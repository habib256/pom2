#!/usr/bin/env bash
# check_package_docs.sh — the Markdown a package carries has no link that
# needs the source tree.
#
# A package ships README.md and THIRD-PARTY.md, and none of CHANGELOG.md,
# DEV.md, TODO.md, docs/, libretro/, tests/, pic/ (owner, 2026-12-04: the
# README links to them online; 3 MB less in every package). Until
# 2026-12-04 the three packagers copied the files as they are, so every
# relative link in them — the README's whole Documentation section — pointed
# at a file the user did not have (reported from a Windows zip, 2026-12-03).
# packaging/package_docs.cmake now writes the copies a package takes, with
# those links made absolute on the release's tag. This checks its output:
#
#   1. no relative link is left in any written file;
#   2. every link it rewrote names a path that EXISTS in this tree — an
#      absolute link to nothing is no better than a relative one;
#   3. the three packagers take the written copies, not the originals;
#   4. none of them ships CHANGELOG.md, DEV.md or TODO.md.
#
# Usage: tools/check_package_docs.sh [--self-test]
set -euo pipefail
export LC_ALL=C

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REF="v0.0.0-check"
BLOB="https://github.com/habib256/pom2/blob/${REF}/"
RAW="https://raw.githubusercontent.com/habib256/pom2/${REF}/"

TMP="$(mktemp -d "${TMPDIR:-/tmp}/pom2_package_docs.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

fail=0
err() { echo "ERROR: $*" >&2; fail=1; }

# Every `](target)` of a file, one per line.
targets() { grep -o -E '\]\([^)]*\)' "$1" | sed -E 's/^\]\(//; s/\)$//' || true; }

# check_tree <source root> <written dir>
check_tree() {
    local src="$1" out="$2" f t path
    for f in "$out"/*.md; do
        while IFS= read -r t; do
            case "$t" in
                "$BLOB"*) path="${t#"$BLOB"}" ;;
                "$RAW"*)  path="${t#"$RAW"}" ;;
                http://*|https://*|mailto:*|'#'*) continue ;;
                *) err "$(basename "$f"): relative link left: ($t)"; continue ;;
            esac
            path="${path%%#*}"
            path="${path//%20/ }"
            [ -e "$src/$path" ] || err "$(basename "$f"): link to a path not in the tree: $path"
        done < <(targets "$f")
    done
}

if [ "${1:-}" = "--self-test" ]; then
    # A tree of the script's own: the rewrite and both refusals.
    S="$TMP/src"; mkdir -p "$S/docs" "$S/pic"
    : > "$S/docs/GUIDE.md"; : > "$S/pic/shot.png"
    cat > "$S/README.md" <<'EOF'
[guide](docs/GUIDE.md#cli) · [site](https://example.org/a.md) · [top](#top)
![shot](pic/shot.png) · [badge ![b](https://example.org/b.svg)](https://example.org)
EOF
    echo "plain" > "$S/THIRD-PARTY.md"
    cmake -DPOM2_DOC_REF="$REF" -DPOM2_DOC_OUT="$TMP/out" -DPOM2_DOC_ROOT="$S" \
          -P "$ROOT/packaging/package_docs.cmake"
    grep -qF "](${BLOB}docs/GUIDE.md#cli)" "$TMP/out/README.md" || err "self-test: link not rewritten"
    grep -qF "](${RAW}pic/shot.png)"       "$TMP/out/README.md" || err "self-test: image not rewritten"
    grep -qF "](https://example.org/a.md)" "$TMP/out/README.md" || err "self-test: absolute link touched"
    grep -qF "](#top)"                     "$TMP/out/README.md" || err "self-test: anchor touched"
    check_tree "$S" "$TMP/out"
    [ "$fail" = 0 ] || { echo "self-test: the good tree was refused" >&2; exit 1; }
    # Negative controls: a link to nothing, and a file copied unrewritten.
    rm "$S/docs/GUIDE.md"
    ( fail=0; check_tree "$S" "$TMP/out"; [ "$fail" = 0 ] ) 2>/dev/null && { echo "self-test: a dead link passed" >&2; exit 1; }
    : > "$S/docs/GUIDE.md"; cp "$S/README.md" "$TMP/out/README.md"
    ( fail=0; check_tree "$S" "$TMP/out"; [ "$fail" = 0 ] ) 2>/dev/null && { echo "self-test: a relative link passed" >&2; exit 1; }
    echo "OK: check_package_docs self-test"
    exit 0
fi

cmake -DPOM2_DOC_REF="$REF" -DPOM2_DOC_OUT="$TMP/out" -P "$ROOT/packaging/package_docs.cmake"
check_tree "$ROOT" "$TMP/out"

# The packagers must take the written copies. The checks read COMMANDS — a
# comment naming the script satisfied the first version of this guard, and
# `copy /y .\README.md` slipped past its anchored patterns (bug hunt
# 2026-12-04).
code() { grep -v -E '^[[:space:]]*(#|REM|::)' "$1"; }
# `grep -q` in a pipeline closes it at the first match, and under pipefail the
# writer's SIGPIPE then fails the whole test — at random, on a long file.
# `has` reads to the end.
has() { code "$1" | grep -E -c -- "$2" >/dev/null; }
has "$ROOT/CMakeLists.txt" 'packaging/package_docs\.cmake' \
    || err "CMakeLists.txt does not run package_docs.cmake"
has "$ROOT/package_windows_release.bat" '^[[:space:]]*cmake .*-P packaging/package_docs\.cmake' \
    || err "package_windows_release.bat does not run package_docs.cmake"
code "$ROOT/package_macos_release.sh" | tr '\n' ' ' | grep -E -c -- 'cmake [^;]*-P packaging/package_docs\.cmake' >/dev/null \
    || err "package_macos_release.sh does not run package_docs.cmake"
# Any copy of a root Markdown file must come from the written directory.
for p in package_windows_release.bat package_macos_release.sh; do
    if code "$ROOT/$p" | grep -E '(^|[[:space:]])(copy|cp|xcopy|robocopy|install)[[:space:]]' \
         | grep -E '(README|CHANGELOG|DEV|TODO|THIRD-PARTY)\.md' | grep -v 'package_docs'; then
        err "$p copies a Markdown file that package_docs.cmake did not write"
    fi
    # The notices and the licence travel with every package.
    has "$ROOT/$p" 'THIRD-PARTY\.md' || err "$p does not ship THIRD-PARTY.md"
    has "$ROOT/$p" 'LICENSE'         || err "$p does not ship LICENSE"
done
if code "$ROOT/CMakeLists.txt" | grep -n -E 'install\(FILES[^)]*[[:space:]/](README|CHANGELOG|DEV|TODO|THIRD-PARTY)\.md'; then
    err "CMakeLists.txt installs a Markdown file unrewritten"
fi

# The long documents stay online. Comment lines may name them.
for p in CMakeLists.txt package_windows_release.bat package_macos_release.sh; do
    if grep -v -E '^[[:space:]]*(#|REM)' "$ROOT/$p" \
         | grep -n -E '(install\(FILES|copy /y|^[[:space:]]*cp |_pom2_pkgdocs_src).*(CHANGELOG|DEV|TODO)\.md'; then
        err "$p ships CHANGELOG.md, DEV.md or TODO.md"
    fi
done
[ -e "$TMP/out/CHANGELOG.md" ] && err "package_docs.cmake still writes CHANGELOG.md"

[ "$fail" = 0 ] || exit 1
echo "OK: packaged Markdown has no link that needs the source tree"
