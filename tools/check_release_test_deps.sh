#!/usr/bin/env bash
# check_release_test_deps.sh — the release quality job must install every
# APT test dependency the CI Linux leg does.
#
# WHY. ci.yml's `linux` leg and release.yml's `quality` job both build the
# whole suite and run the same inventory + skip guards, but from two
# hand-kept `apt-get install` lists. When they drift, a test gated on a
# package present on one and not the other runs there and is MISSING on the
# other, and the inventory ratchet (tools/ctest_registered.txt) fails the
# release AFTER the 180-minute build, with the Release already half made.
# This is exactly what adbe2999 set up: it added `cc65`
# (calibration_payload_current) to ci.yml only, so the next rehearsal would
# have failed `check_ctest_inventory.sh .` in `quality`. The same drift hit
# ghostscript and the fr_FR locale on 2026-11-02.
#
# The invariant: release quality installs a SUPERSET of the CI Linux leg's
# test dependencies, minus an explicit allowlist. autofs is on the list: it
# needs a live-automounter setup step the release job does not run, and
# session_machine's /net cases then self-report "not run here" with no SKIP
# line, so the skip guard stays green without it.
#
#   tools/check_release_test_deps.sh            # compare the two workflows
#   tools/check_release_test_deps.sh --self-test
#
# The block in each file is the one whose package list carries BOTH
# `ghostscript` and `locales` — the full test-dependency install, told apart
# from the GL / Xvfb / WASM installs that each file also has.
set -euo pipefail
export LC_ALL=C

# Packages allowed in the CI leg but not in the release job, each with why.
ALLOW='autofs'   # needs the automounter step release does not run (/net cases self-skip)

# pkgs <file> → the test-dependency install block's packages, one per line.
# Joins `apt-get install` continuation lines and keeps the block that names
# both ghostscript and locales.
pkgs() {
    awk '
        # Options may stand before the verb: ci.yml writes `-o Acquire::…`.
        /apt-get[ \t]+(-[^ \t]+[ \t]+([^- \t][^ \t]*[ \t]+)?)*install/ { inblk = 1; buf = ""; }
        inblk {
            line = $0
            sub(/#.*/, "", line)
            buf = buf " " line
            if (line !~ /\\[ \t]*$/) {       # last physical line of the block
                inblk = 0
                if (buf ~ /ghostscript/ && buf ~ /locales/) { print buf; found = 1 }
            }
        }
        END { exit found ? 0 : 3 }
    ' "$1" | tr ' \\' '\n\n' | awk 'NF' \
      | grep -vE '^(sudo|apt-get|apt|install|-y|--no-install-recommends|update|-qq|-o|Acquire::Retries=[0-9]+|run:)$' \
      | sort -u
}

# missing <ci-file> <release-file> → packages in CI minus allowlist minus release.
missing() {
    local ci rel allow
    # `|| return`: the caller's own `||` turns errexit off in here, and an
    # empty CI list would have nothing missing.
    ci=$(pkgs "$1") || return 2
    rel=$(pkgs "$2") || return 2
    allow=$(printf '%s\n' $ALLOW | sort -u)
    comm -23 <(comm -23 <(printf '%s\n' "$ci") <(printf '%s\n' "$allow")) \
             <(printf '%s\n' "$rel")
}

self_test() {
    local tmp; tmp=$(mktemp -d); trap 'rm -rf "$tmp"' RETURN
    cat > "$tmp/ci.yml" <<'EOF'
  linux:
    steps:
      - name: Install build dependencies
        run: |
          sudo apt-get -o Acquire::Retries=3 update
          sudo apt-get -o Acquire::Retries=3 install -y --no-install-recommends \
            cmake g++ ghostscript locales autofs cc65
  gl:
    steps:
      - run: sudo apt-get install -y --no-install-recommends xvfb mesa-utils
EOF
    # Release missing cc65 → fail, naming it; autofs allowed to differ.
    cat > "$tmp/rel-bad.yml" <<'EOF'
  quality:
    steps:
      - run: |
          sudo apt-get install -y --no-install-recommends \
            cmake g++ ghostscript locales
EOF
    out=$(missing "$tmp/ci.yml" "$tmp/rel-bad.yml")
    [ "$out" = "cc65" ] || { echo "self-test: expected cc65 missing, got '$out'"; return 1; }
    echo "  ok: a test dep in CI but not the release job is caught, by name"
    # Release with cc65 (and without the allowlisted autofs) → clean.
    cat > "$tmp/rel-ok.yml" <<'EOF'
  quality:
    steps:
      - run: |
          sudo apt-get install -y --no-install-recommends \
            cmake g++ ghostscript locales cc65
EOF
    out=$(missing "$tmp/ci.yml" "$tmp/rel-ok.yml")
    [ -z "$out" ] || { echo "self-test: a matching release job was flagged: '$out'"; return 1; }
    echo "  ok: a release job that matches (allowlist aside) passes"
    # A file with no test-dep block is an error, not a silent pass.
    printf 'jobs:\n  a:\n    steps: []\n' > "$tmp/none.yml"
    if pkgs "$tmp/none.yml" >/dev/null 2>&1; then
        echo "self-test: a file with no test-dep install block passed"; return 1
    fi
    if missing "$tmp/none.yml" "$tmp/rel-ok.yml" >/dev/null 2>&1 ||
       missing "$tmp/ci.yml" "$tmp/none.yml" >/dev/null 2>&1; then
        echo "self-test: the comparison passed with one block missing"; return 1
    fi
    echo "  ok: a missing test-dep block is an error, in either file"
    echo "check_release_test_deps: self-test passed"
}

if [ "${1:-}" = "--self-test" ]; then self_test; exit $?; fi

cd "$(dirname "$0")/.."
CI=.github/workflows/ci.yml
REL=.github/workflows/release.yml
out=$(missing "$CI" "$REL") || {
    echo "::error::could not find the test-dependency install block in a workflow"; exit 2
}
if [ -n "$out" ]; then
    echo "::error::release.yml's quality job is missing test dependencies the CI Linux leg installs:"
    printf '  %s\n' $out
    echo "Add them to release.yml's 'Install build dependencies', or (if deliberate) to ALLOW in this script."
    exit 1
fi
echo "check_release_test_deps: passed (release quality installs every CI test dependency)."
