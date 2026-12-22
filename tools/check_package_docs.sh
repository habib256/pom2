#!/usr/bin/env bash
# check_package_docs.sh — the Markdown a package carries has no link that
# needs the source tree.
#
# A package ships README.md and THIRD-PARTY.md, and none of CHANGELOG.md,
# DEV.md, TODO.md, docs/, libretro/, tests/ (owner, 2026-12-04: the README
# links to them online; 3 MB less in every package). pic/ ships as
# application data, but not where the README sits on Linux or macOS, so the
# README's relative image links did not resolve there. Until
# 2026-12-04 the three packagers copied the files as they are, so every
# relative link in them — the README's whole Documentation section — pointed
# at a file the user did not have (reported from a Windows zip, 2026-12-03).
# packaging/package_docs.cmake now writes the copies a package takes, with
# those links made absolute on the release's tag. This checks its output:
#
#   1. no relative link is left in any written file — the inline form
#      `](path)`, and the forms the rewrite does NOT handle, refused
#      outright: a reference definition `[r1]: path`, an HTML `href=`,
#      `src=`, `srcset=` or `poster=` value inside a tag (split over lines
#      or not), quoted either way or not at all, and an inline link whose
#      destination is on the next line. Code is not a link: fenced blocks
#      and code spans are not read. Any scheme (`ftp:`, `data:`, …) is
#      absolute;
#   1b. no IMAGE points at a `…/blob/…` page (github.com or www.github.com):
#      that is GitHub's HTML page around the picture, so the image breaks —
#      unless it ends in `?raw=true`, which GitHub answers with the bytes.
#      Images are `![alt](…)` and the src / srcset / poster of an <img>, a
#      <source> or a <video>. package_docs.cmake's image rule misses an alt
#      text holding a `]` (`![a [1] b](pic/x.png)`), and its link rule then
#      makes the target a blob URL;
#   2. every link it rewrote names a path that EXISTS in this tree — an
#      absolute link to nothing is no better than a relative one. In a git
#      work tree "exists" means TRACKED (`git ls-files --error-unmatch`): an
#      untracked local file is not on the tag the link names. Outside one
#      (the self-test's tree) it falls back to `-e`. A `..` path segment is
#      refused whatever it names: on the tag it climbs out of the repository;
#   3. the three packagers take the written copies, not the originals;
#   4. none of them ships CHANGELOG.md, DEV.md or TODO.md;
#   5. the THIRD-PARTY.md a package takes still carries the notices that
#      licences require in a binary distribution (BSD-3-Clause clause 2,
#      MIT): Dear ImGui's ("Omar Cornut"), the MAME files' ("MAMEdev") and
#      the BSD clause-2 sentence itself. Line breaks and runs of spaces are
#      ignored, so a re-wrapped notice still counts.
#
# Usage: tools/check_package_docs.sh [--self-test]
set -euo pipefail
export LC_ALL=C
# git honours these over `git -C <dir>`: run from a hook (a pre-commit sets
# GIT_INDEX_FILE), the self-test's `git -C "$S" init/add` wrote its scratch
# files into the REAL index, and in_tree would read the wrong repository.
unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_COMMON_DIR

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REF="v0.0.0-check"
BLOB="https://github.com/habib256/pom2/blob/${REF}/"
RAW="https://raw.githubusercontent.com/habib256/pom2/${REF}/"

TMP="$(mktemp -d "${TMPDIR:-/tmp}/pom2_package_docs.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

fail=0
err() { echo "ERROR: $*" >&2; fail=1; }
# A file's commands: comment lines dropped (used by installs_md and below).
code() { grep -v -E '^[[:space:]]*(#|REM|::)' "$1"; }

# A file as PROSE, on stdout: fenced code blocks blanked (their lines kept,
# so line numbers hold) and code spans removed. Code is not a link: a
# `src=foo` in backticks, an `IMGUI_SRC=$HOME/imgui` or an `<iframe src=…>`
# example in a fence is not refused. (Fences: ``` or ~~~, up to three spaces
# of indent, closed by the same character. Code spans: single backticks.)
prose() {
    awk '
        !fence && /^ ? ? ?```/ { fence = "b"; print ""; next }
        !fence && /^ ? ? ?~~~/ { fence = "t"; print ""; next }
        fence == "b" && /^ ? ? ?```/ { fence = ""; print ""; next }
        fence == "t" && /^ ? ? ?~~~/ { fence = ""; print ""; next }
        fence { print ""; next }
        { print }
    ' "$1" | sed -E 's/`[^`]*`//g'
}

# Every HTML tag of the prose on stdin, one per line; a tag written across
# lines (`<img` on one, `src=…>` on the next) comes out whole.
tags() { tr '\n' ' ' | grep -o -E '<[A-Za-z][^<>]*>' || true; }

# The URLs of a srcset value on stdin (HTML's own parse: a URL is a run of
# non-space characters, so it may hold a comma; candidates are separated by
# the comma after a descriptor, or one that ends the URL).
srcset_urls() {
    awk '{
        s = $0
        while (s != "") {
            sub(/^[ \t,]+/, "", s)
            if (s == "") break
            match(s, /^[^ \t]+/)
            url = substr(s, 1, RLENGTH); s = substr(s, RLENGTH + 1)
            if (url ~ /,$/) { sub(/,+$/, "", url); print url; continue }
            print url
            if (match(s, /,/)) s = substr(s, RSTART + 1); else s = ""
        }
    }'
}

# The value of every `href=` / `src=` / `srcset=` / `poster=` attribute of the
# tags read on stdin, one per line, in either quote or none
# (`<img src=pic/x.png>` is HTML too); a srcset gives the URL of each of its
# candidates. An attribute is read only inside a tag and after a space: a
# `data-src="x.png"` or a prose `href = 3` is not one.
attr_values() {
    local a v
    grep -o -i -E "(^|[[:space:]<])(href|src|srcset|poster)[[:space:]]*=[[:space:]]*(\"[^\"]*\"|'[^']*'|[^[:space:]\"'>]+)" \
        | while IFS= read -r a; do
            a="$(printf '%s\n' "$a" | sed -E 's/^[[:space:]<]+//')"
            v="$(printf '%s\n' "$a" | sed -E "s/^[^=]*=[[:space:]]*//; s/^[\"']//; s/[\"']\$//")"
            case "$a" in
                [Ss][Rr][Cc][Ss][Ee][Tt]*) printf '%s\n' "$v" | srcset_urls ;;
                *) printf '%s\n' "$v" ;;
            esac
        done || true
}

# Every link target of a file's prose, one per line: the inline
# `](target)`, a reference definition `[label]: target` (not a footnote
# `[^n]:`), and an HTML `href=` / `src=` / `srcset=` / `poster=` value. The
# last two are forms package_docs.cmake does not rewrite; listing them here
# is what refuses them.
targets() {
    local p
    p="$(prose "$1")"
    printf '%s\n' "$p" | grep -o -E '\]\([^)]*\)' | sed -E 's/^\]\(//; s/\)$//' || true
    printf '%s\n' "$p" | grep -E '^ {0,3}\[[^]^][^]]*\]:[[:space:]]*[^[:space:]]' \
        | sed -E 's/^ {0,3}\[[^]]*\]:[[:space:]]*<?([^[:space:]>]+).*/\1/' || true
    printf '%s\n' "$p" | tags | attr_values
}

# Every IMAGE target of a file's prose: `![alt](target)`, an alt text holding
# a `]` included, and the src / srcset / poster of an <img>, a <source> (in a
# <picture>) or a <video>.
image_targets() {
    local p
    p="$(prose "$1")"
    printf '%s\n' "$p" | grep -o -E '!\[([^]]|\]+[^](])*\]+\([^)]*\)' | sed -E 's/.*\]\(//; s/\)$//' || true
    printf '%s\n' "$p" | tags | { grep -i -E '^<(img|source|video)[[:space:]/>]' || true; } | attr_values
}

# in_tree <source root> <path>: tracked when the root is a git work tree.
in_tree() {
    local top
    if top="$(git -C "$1" rev-parse --show-toplevel 2>/dev/null)" &&
       [ "$(cd "$top" && pwd -P)" = "$(cd "$1" && pwd -P)" ]; then
        git -C "$1" ls-files --error-unmatch -- "$2" >/dev/null 2>&1
    else
        [ -e "$1/$2" ]
    fi
}

# check_tree <source root> <written dir>
check_tree() {
    local src="$1" out="$2" f t path lines
    local scheme='^[A-Za-z][A-Za-z0-9+.-]*:'
    for f in "$out"/*.md; do
        while IFS= read -r t; do
            case "$t" in
                "$BLOB"*) path="${t#"$BLOB"}" ;;
                "$RAW"*)  path="${t#"$RAW"}" ;;
                '#'*) continue ;;
                *)  # Any scheme is absolute: http(s), mailto, ftp, data, …
                    [[ $t =~ $scheme ]] && continue
                    err "$(basename "$f"): relative link left: ($t)"; continue ;;
            esac
            path="${path%%#*}"
            path="${path%%\?*}"
            path="${path//%20/ }"
            case "/$path/" in
                */../*) err "$(basename "$f"): link climbs out of the tree: $path"; continue ;;
            esac
            in_tree "$src" "$path" || err "$(basename "$f"): link to a path not in the tree: $path"
        done < <(targets "$f")
        while IFS= read -r t; do
            case "$t" in
                *'?raw=true'|*'?raw=true&'*|*'&raw=true'|*'&raw=true&'*) ;;   # GitHub serves the bytes
                http://github.com/*/blob/*|https://github.com/*/blob/*|\
                http://www.github.com/*/blob/*|https://www.github.com/*/blob/*)
                    err "$(basename "$f"): image on a blob page (HTML, not the picture; use the raw URL): $t" ;;
            esac
        done < <(image_targets "$f")
        # `[text](` with its destination on the next line is a link to
        # CommonMark, and neither package_docs.cmake nor `targets` reads it.
        lines="$(prose "$f" | grep -n -E '\]\([[:space:]]*$' | cut -d: -f1 | tr '\n' ' ' || true)"
        [ -z "$lines" ] || err "$(basename "$f"): a link whose destination is on the next line (line ${lines% }): write it on one line"
    done
}

# installs_md <CMakeLists.txt>: an install(FILES …) call that names a root
# Markdown file, written on one line or across several (the file is read as
# one line; a call holds no ')' before its own).
installs_md() {
    code "$1" | tr '\n' ' ' | grep -o -E 'install\([[:space:]]*FILES[^)]*\)' \
        | grep -E '[[:space:]/"](README|CHANGELOG|DEV|TODO|THIRD-PARTY)\.md' || true
}

# notices <written THIRD-PARTY.md>: the notices a binary package must
# reproduce are still there (item 5 above), whitespace flattened.
notices() {
    local flat phrase
    flat=" $(tr '\n\t' '  ' < "$1" | tr -s ' ') "
    for phrase in "Omar Cornut" "MAMEdev" \
        "Redistributions in binary form must reproduce the above copyright notice"; do
        case "$flat" in
            *"$phrase"*) ;;
            *) err "$(basename "$1"): the notice \"$phrase\" is missing" ;;
        esac
    done
}

if [ "${1:-}" = "--self-test" ]; then
    # The notices: a THIRD-PARTY.md without them is refused, one with them
    # (the BSD sentence wrapped and indented, as MAME's text is) passes, and
    # one that lost a single notice is refused.
    printf 'plain\n' > "$TMP/tp_none.md"
    ( fail=0; notices "$TMP/tp_none.md"; [ "$fail" = 0 ] ) 2>/dev/null \
        && { echo "self-test: a THIRD-PARTY.md without notices passed" >&2; exit 1; }
    printf '%s\n' 'Copyright (c) 2014-2026 Omar Cornut' \
        'Copyright (c) MAMEdev and contributors' \
        '2. Redistributions in binary form must reproduce the above copyright' \
        '   notice, this list of conditions and the following disclaimer' > "$TMP/tp_all.md"
    ( fail=0; notices "$TMP/tp_all.md"; [ "$fail" = 0 ] ) \
        || { echo "self-test: a THIRD-PARTY.md with every notice was refused" >&2; exit 1; }
    grep -v MAMEdev "$TMP/tp_all.md" > "$TMP/tp_nomame.md"
    ( fail=0; notices "$TMP/tp_nomame.md"; [ "$fail" = 0 ] ) 2>/dev/null \
        && { echo "self-test: a THIRD-PARTY.md without the MAME notice passed" >&2; exit 1; }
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
    # Negative controls for the forms the rewrite leaves alone, and a `..`
    # segment it does rewrite: each line, added to a good README, must fail.
    : > "$TMP/outside.md"   # it exists: the refusal must come from the `..`
    cp "$S/README.md" "$TMP/README.good"
    refused() {
        { cat "$TMP/README.good"; printf '%s\n' "$2"; } > "$S/README.md"
        rm -rf "$TMP/neg"
        cmake -DPOM2_DOC_REF="$REF" -DPOM2_DOC_OUT="$TMP/neg" -DPOM2_DOC_ROOT="$S" \
              -P "$ROOT/packaging/package_docs.cmake" >/dev/null
        ( fail=0; check_tree "$S" "$TMP/neg"; [ "$fail" = 0 ] ) 2>/dev/null \
            && { echo "self-test: $1 passed" >&2; exit 1; }
        cp "$TMP/README.good" "$S/README.md"
    }
    refused "a relative reference definition" '[r1]: docs/GUIDE.md'
    refused "an indented reference definition" '  [r2]: <docs/GUIDE.md> "title"'
    refused "a relative HTML href"            '<a href="docs/GUIDE.md">guide</a>'
    refused "a relative HTML src"             "<img src='pic/shot.png' alt=shot>"
    refused "an unquoted HTML src"            '<img src=pic/shot.png>'
    refused "an unquoted HTML href"           '<a href=docs/GUIDE.md>guide</a>'
    refused "a relative HTML srcset"          '<img srcset="https://example.org/a.png 1x, pic/shot.png 2x" alt="s">'
    refused "an unquoted HTML srcset"         '<img alt=s srcset=pic/shot.png>'
    refused "an image whose alt holds a ]"    '![shot [1]](pic/shot.png)'
    refused "an HTML image on a blob page"    "<img src=\"${BLOB}pic/shot.png\">"
    refused "an image on a blob page"         "![shot](${BLOB}pic/shot.png)"
    refused "a .. path segment"               '[up](../outside.md)'
    refused "a nested .. path segment"        '[up](docs/../../outside.md)'
    refused "a destination on the next line"  $'[g](\ndocs/GUIDE.md)'
    refused "a relative video poster"         '<video poster="pic/shot.png" src="https://example.org/v.mp4">'
    refused "a picture source on a blob page" "<picture><source srcset=\"${BLOB}pic/shot.png\"><img src=\"${RAW}pic/shot.png\"></picture>"
    refused "an <img> split over two lines"   $'<img alt="s"\n     src="pic/shot.png">'
    refused "a split <img> on a blob page"    $'<img alt="s"\n     src="'"${BLOB}"$'pic/shot.png">'
    refused "an image on www.github.com/blob" '![s](https://www.github.com/habib256/pom2/blob/main/pic/shot.png)'
    refused "a relative src after a code span" '`code` <img src="pic/shot.png">'
    # An absolute reference definition, a footnote, absolute HTML values
    # (unquoted, a srcset) and a LINK to a blob page are not refused.
    { cat "$TMP/README.good"
      printf '%s\n' '[r3]: https://example.org/r.md' '[^1]: a note' \
          '<img src=https://example.org/x.png alt=x>' \
          '<img srcset="https://example.org/a.png 1x, https://example.org/b.png 2x">' \
          "[on GitHub](${BLOB}docs/GUIDE.md) <a href=${BLOB}docs/GUIDE.md>guide</a>"
    } > "$S/README.md"
    rm -rf "$TMP/neg"
    cmake -DPOM2_DOC_REF="$REF" -DPOM2_DOC_OUT="$TMP/neg" -DPOM2_DOC_ROOT="$S" \
          -P "$ROOT/packaging/package_docs.cmake" >/dev/null
    check_tree "$S" "$TMP/neg"
    [ "$fail" = 0 ] || { echo "self-test: an absolute reference, a footnote, an absolute HTML value or a blob link was refused" >&2; exit 1; }
    cp "$TMP/README.good" "$S/README.md"
    # Positive controls: Markdown that is fine and that an earlier version
    # refused — code is not a link (a code span, an environment variable and
    # an <iframe> in fences of both kinds), an attribute is one only inside a
    # tag and after a space, any scheme is absolute, a srcset URL may hold a
    # comma, and GitHub serves a blob image's bytes with ?raw=true.
    accepted() {
        { cat "$TMP/README.good"; printf '%s\n' "$2"; } > "$S/README.md"
        rm -rf "$TMP/pos"
        cmake -DPOM2_DOC_REF="$REF" -DPOM2_DOC_OUT="$TMP/pos" -DPOM2_DOC_ROOT="$S" \
              -P "$ROOT/packaging/package_docs.cmake" >/dev/null
        ( fail=0; check_tree "$S" "$TMP/pos"; [ "$fail" = 0 ] ) \
            || { echo "self-test: $1 was refused" >&2; exit 1; }
        cp "$TMP/README.good" "$S/README.md"
    }
    accepted "a code span"                    'Set `src=foo` or `href="docs/x.md"`.'
    accepted "prose"                          'If href = 3 and src = 4, data-src="x.png".'
    accepted "an environment variable in a fence" $'```sh\nIMGUI_SRC=$HOME/imgui ./setup_imgui.sh\n```'
    accepted "an HTML example in a fence"     $'~~~html\n<iframe src="pom2/index.html?embed=1">\n<img src=pic/x.png>\n~~~'
    accepted "data-src in a tag"              '<img data-src="x.png" src="https://example.org/x.png">'
    accepted "a blob image with ?raw=true"    "![s](${BLOB}pic/shot.png?raw=true)"
    accepted "a data: URI"                    '![d](data:image/png;base64,iVBORw0KGgo=)'
    accepted "an ftp: link"                   '[f](ftp://example.org/pub/x.dsk)'
    accepted "a srcset URL holding a comma"   '<img srcset="https://example.org/a,b.png 1x, https://example.org/c.png 2x">'
    accepted "a raw picture source"           "<picture><source srcset=\"${RAW}pic/shot.png\"></picture>"
    # In a git work tree, a file that exists but is not tracked is not on the
    # tag: refused. Tracked, it passes.
    if command -v git >/dev/null 2>&1; then
        git -C "$S" init -q
        git -C "$S" add README.md THIRD-PARTY.md pic/shot.png
        ( fail=0; check_tree "$S" "$TMP/out"; [ "$fail" = 0 ] ) 2>/dev/null \
            && { echo "self-test: an untracked file passed" >&2; exit 1; }
        git -C "$S" add docs/GUIDE.md
        check_tree "$S" "$TMP/out"
        [ "$fail" = 0 ] || { echo "self-test: a tracked file was refused" >&2; exit 1; }
        rm -rf "$S/.git"
    fi
    # install(FILES README.md) written across lines is still a copy unrewritten.
    printf 'install(FILES\n    LICENSE\n    README.md\n    DESTINATION doc)\n' > "$TMP/CMakeLists.txt"
    [ -n "$(installs_md "$TMP/CMakeLists.txt")" ] || { echo "self-test: a multi-line install(FILES README.md) passed" >&2; exit 1; }
    printf 'install(FILES ${generated}/README.md LICENSE\n        DESTINATION doc)\n' > "$TMP/CMakeLists.txt"
    [ -z "$(installs_md "$TMP/CMakeLists.txt")" ] && { echo "self-test: an install of README.md on one line passed" >&2; exit 1; }
    printf 'install(FILES ${_pom2_pkgdocs_out} LICENSE\n        DESTINATION doc)\n' > "$TMP/CMakeLists.txt"
    [ -z "$(installs_md "$TMP/CMakeLists.txt")" ] || { echo "self-test: the written copies were refused" >&2; exit 1; }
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
notices "$TMP/out/THIRD-PARTY.md"

# The packagers must take the written copies. The checks read COMMANDS — a
# comment naming the script satisfied the first version of this guard, and
# `copy /y .\README.md` slipped past its anchored patterns (bug hunt
# 2026-12-04).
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
if [ -n "$(installs_md "$ROOT/CMakeLists.txt")" ]; then
    installs_md "$ROOT/CMakeLists.txt" >&2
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
