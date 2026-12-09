#!/usr/bin/env bash
# check_probe_outputs.sh — a probe writes under pom2test::probeOutDir()
# (tests/ProbeOutDir.h: --out, then $POM2_PROBE_OUT, then $TMPDIR/pom2_probes),
# never into the cwd or a fixed /tmp path. Two probes did (bug hunt
# 2026-11-01 round 3, CLI-3 / CLI-4): one wrote <base>.hgr1/2 into the repo
# root it requires as its cwd, one hard-coded /tmp. This scan fails on an
# fopen / fopenUtf8 / ofstream whose path IS a string literal — bare or
# through pom2::fsPath(...), with ( or { — (its first argument, not a literal
# inside a path built from --out), or on a "/tmp/" literal, in any probe
# source. The UTF-8 spellings CLAUDE.md requires were invisible to it until
# 2026-12-10, and a glob that matched nothing passed.
#
# Usage: tools/check_probe_outputs.sh [--self-test]
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

PATTERN='((pom2::)?fopen(Utf8)?\s*|ofstream\s+[A-Za-z_][A-Za-z_0-9]*\s*)[({]\s*(pom2::fsPath\s*\(\s*)?"|"/tmp/'

scan() {   # $@ = files; prints hits, returns 1 when any
    local bad=0 f hit
    for f in "$@"; do
        [ -f "$f" ] || continue
        while IFS= read -r hit; do
            echo "${f#$root/}:$hit" >&2; bad=1
        done < <(grep -n -E "$PATTERN" "$f" | grep -v -E '^\s*[0-9]+:\s*//' || true)
    done
    return "$bad"
}

if [ "${1:-}" = "--self-test" ]; then
    tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
    n=0
    for line in 'FILE* f = fopen("x.ppm", "wb");' \
                'FILE* f = pom2::fopenUtf8("frame.ppm", "wb");' \
                'std::ofstream o(pom2::fsPath("dump.bin"));' \
                'std::ofstream o{"x"};' \
                'const char* p = "/tmp/out";'; do
        n=$((n + 1)); printf '%s\n' "$line" > "$tmp/neg$n.cpp"
        if scan "$tmp/neg$n.cpp" 2>/dev/null; then
            echo "check_probe_outputs self-test: missed: $line"; exit 1
        fi
    done
    printf '%s\n' 'FILE* f = pom2::fopenUtf8(pom2test::probeOutDir(argc, argv) + "/x", "wb");' \
                  '// fopen("comment.ppm")' > "$tmp/pos.cpp"
    scan "$tmp/pos.cpp" 2>/dev/null || { echo "check_probe_outputs self-test: a good write refused"; exit 1; }
    echo "check_probe_outputs self-test OK"
    exit 0
fi

shopt -s nullglob
files=("$root"/tests/*probe*.cpp "$root"/tests/*_dump.cpp)
[ "${#files[@]}" -gt 0 ] || { echo "check_probe_outputs: no probe source matched — the glob is wrong" >&2; exit 1; }
scan "${files[@]}" || { echo "check_probe_outputs: write under pom2test::probeOutDir() (tests/ProbeOutDir.h)" >&2; exit 1; }
echo "check_probe_outputs: no probe writes to a literal path (${#files[@]} sources)"
