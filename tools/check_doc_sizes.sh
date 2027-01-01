#!/usr/bin/env bash
# POM2 — size limits of the pages a reader opens first.
#
# CLAUDE.md is loaded whole in every session, DEV.md is the index of docs/dev/,
# and a docs/dev page is meant to be read in one go. A page over its limit is
# split by topic, never trimmed of evidence.
#
#   tools/check_doc_sizes.sh               # check (non-zero on failure)
#   tools/check_doc_sizes.sh --self-test   # prove the check fails when it must

set -uo pipefail

CLAUDE_MAX=8192       # bytes
DEV_INDEX_MAX=12288   # bytes
DEV_PAGE_MAX=40000    # bytes, each docs/dev/*.md

check() {   # check <root>
    local root="$1" fail=0 f size
    limit() {   # limit <file> <max>
        [ -f "$root/$1" ] || { echo "check_doc_sizes: missing $1" >&2; fail=1; return; }
        size=$(wc -c < "$root/$1" | tr -d ' ')
        if [ "$size" -gt "$2" ]; then
            echo "check_doc_sizes: $1 is $size bytes, limit $2" >&2
            fail=1
        fi
    }
    limit CLAUDE.md "$CLAUDE_MAX"
    limit DEV.md "$DEV_INDEX_MAX"
    for f in "$root"/docs/dev/*.md; do
        [ -f "$f" ] || { echo "check_doc_sizes: no page in docs/dev/" >&2; fail=1; break; }
        limit "docs/dev/$(basename "$f")" "$DEV_PAGE_MAX"
    done
    return $fail
}

if [ "${1:-}" = "--self-test" ]; then
    tmp=$(mktemp -d) || exit 1
    trap 'rm -rf "$tmp"' EXIT
    mkdir -p "$tmp/docs/dev"
    echo "# rules" > "$tmp/CLAUDE.md"
    echo "# index" > "$tmp/DEV.md"
    echo "# page"  > "$tmp/docs/dev/a.md"
    check "$tmp" 2>/dev/null || { echo "check_doc_sizes: self-test: a small tree was refused" >&2; exit 1; }
    head -c $((DEV_PAGE_MAX + 1)) /dev/zero | tr '\0' 'x' > "$tmp/docs/dev/b.md"
    if check "$tmp" 2>/dev/null; then echo "check_doc_sizes: self-test: an oversize page passed" >&2; exit 1; fi
    rm "$tmp/docs/dev/b.md"
    head -c $((DEV_INDEX_MAX + 1)) /dev/zero | tr '\0' 'x' > "$tmp/DEV.md"
    if check "$tmp" 2>/dev/null; then echo "check_doc_sizes: self-test: an oversize DEV.md passed" >&2; exit 1; fi
    echo "# index" > "$tmp/DEV.md"
    head -c $((CLAUDE_MAX + 1)) /dev/zero | tr '\0' 'x' > "$tmp/CLAUDE.md"
    if check "$tmp" 2>/dev/null; then echo "check_doc_sizes: self-test: an oversize CLAUDE.md passed" >&2; exit 1; fi
    echo "check_doc_sizes: self-test passed"
    exit 0
fi

cd "$(dirname "$0")/.."
if check .; then
    echo "check_doc_sizes: passed"
else
    exit 1
fi
