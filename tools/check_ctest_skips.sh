#!/usr/bin/env bash
# check_ctest_skips.sh <build-dir> — after `ctest`, fail if a test SKIPPED.
#
# CI fetches every ROM and test disk (tools/fetch_test_media.py), so a test that
# skips has lost something it needs — a dump renamed, a probe path moved — and
# the green suite hides that the L0 path stopped being exercised (TODO G5-15).
# Two shapes are caught:
#   · a line of test output that starts with "SKIP", from
#     <build>/Testing/Temporary/LastTest.log — tests that print it and return
#     0, which ctest counts as a pass (and a SKIP_RETURN_CODE test, which
#     that log ALSO records as "Test Passed.");
#   · ctest's own "***Skipped" status, from its console output, which is the
#     only place it appears — pass that file as the second argument
#     (`ctest ... | tee ctest-console.log`).
# ALLOW lists the deliberate ones, as `test-name <tab> output fragment`.
#
# Usage: tools/check_ctest_skips.sh <build-dir> [<ctest-console-log>] | --self-test
set -euo pipefail
export LC_ALL=C

ALLOW=$(printf '%s\n' \
  $'iic_onboard_smartport_smoke\tPOM2_TRACE_HDV' \
  $'crt_glass_resample\t*' \
  $'crt_glass_knobs\t*' \
  $'crt_barrel_view\t*' \
  $'voxel3d_targets\t*' \
  $'videx_videoterm_boot\t*' \
  $'card_snapshot_contract\tVideoterm+ROM' \
  $'arekkusu_disks\t*' \
  $'ssi263_native\tssi263a.bin' \
  $'host_pacing_law\tsc01a.bin' \
  $'ai_control_server_smoke\t[::1]: skipped' \
  $'served_media_mount\tthis volume tells cases apart' \
  $'served_media_mount\tno symbolic link here' \
  $'served_media_mount\tweakly_canonical keeps the case here' \
  $'served_media_mount\tno lock folder here' \
  $'prodos_volume_smoke\tsymlink guard SKIPPED' \
  $'prodos_volume_smoke\tsymlink write-through SKIPPED' \
  $'prodos_volume_smoke\tfile mode case skipped on Windows' \
  $'prodos_volume_smoke\tunreadable-file case skipped' \
  $'atomic_file_replace\tthis filesystem has no' \
  $'session_machine\tstale undo: skipped' \
  $'media_source\tno symlink here' \
  $'adt_udp\tno sockets in this build' \
  $'rom_fetch_archive_down\tresolved in the sandbox' \
  $'postscript_render\tPGM header comments are skipped' \
  $'iwm_mig_snapshot\tlength-skipped' \
  $'user_layouts\thand-named files skipped' \
  $'slirp_loopback_fence\tpadding skipped' \
  $'served_media_mount\tcross-process refusal is skipped' \
  $'tomharte_6502\tSKIP (skiplist)' \
  $'tomharte_65c02\tSKIP (skiplist)' )
# Since 2026-12-09 the scan also reads "skipped" anywhere in a line and
# "name: SKIP" (bug hunt 2026-12-09: "A (P6): roms/diskii_p6.rom absent,
# skipped" and "(//c $C060 fence SKIPPED — no //c ROM)" passed). The lines
# just above are the ones that wording now catches and that are no missing
# fixture: a host without IPv6 loopback, symlinks or file modes (Windows), a
# runner as root (a folder that stays writable, a file that stays
# readable), the browser build's missing sockets, the sandbox of
# rom_fetch_archive_down, three success messages that use the word, and Tom
# Harte's own skip list of opcodes no 6502 defines.
# Since 2026-12-20: a host that refuses unprivileged ICMP (slirp's padding
# case) or has no lock folder (served_media_mount) — host facts, not fixtures.
# Since 2026-11-01 the test-media archive (pom2_media_20261119_1827 today) carries every disk and
# ROM the suite opens — the SoftCard II's CP/M 2.28B, the Applicard's boot
# disk and ROM, the UltraTerm's ROMs, the Premium SoftCard's CP/M 2.25 and
# 2.26, the a2audit and mb-audit disks, Saturn's software disk — so
# softcard2_card, applicard_card, videx_ultraterm, premium_softcard, a2audit,
# mb_audit and saturn_card may not skip any more. A new medium goes into the
# archive AND tools/test_media.sha256, not into this list.
# arekkusu_disks runs arekkusu42's FLOATBUS / VIDMODES disks, which are
# optional local references (disks_5.4/arekkusu/, not in the test-media
# archive), so its skip is allowed in both shapes (`*`). The ROMs it also
# needs are covered by the many tests that may not skip.
# videx_videoterm_boot is the one ROM-gated test whose dumps are deliberately
# NOT in the test-media item: the Videoterm firmware and character ROMs are
# third-party and are fetched at run time (POM2's ROM archive, then
# RetroBIOS's a2vidtrm.zip). The card itself stays covered on CI by
# videx_videoterm_bus / _render / _snapshot, which use synthetic ROMs.
# card_snapshot_contract's Videoterm+ROM entry skips for the same reason; its
# bare VidexVideoterm entry still runs every contract phase.
# ssi263_native's second half runs the SSI-263A parameter ROM
# (roms/ssi263a.bin), which is not in the TEST-MEDIA archive (it is in
# POM2's ROM archive since 2026-12-17, which CI does not read). Its first half — the engine on a
# made-up table, the ROM gate and the fallback — runs everywhere. Remove this
# line, and host_pacing_law's (roms/sc01a.bin), in the commit that adds the
# dumps to tools/test_media.sha256 and a new test-media item.
# The four GL tests (the three CRT ones + voxel3d_targets) depend on an
# OpenGL context (the main Linux leg has none; the `gl-software` job gives
# them one and requires that they run). The main
# Linux job installs libslirp, so slirp_loopback_fence may not skip.
# Since 2026-11-02 it also installs ghostscript and the fr_FR.UTF-8 locale,
# so postscript_render's bounded-raster jobs and imagewriter_pdf's
# decimal-comma case may not skip either.

scan() {  # scan <LastTest.log> → "test<TAB>line" for every printed skip
    # ANYWHERE in the line and case-insensitively, not `^SKIP`. Two
    # independent audits (2026-11-01) found ~33 sites in 24 files that skip a
    # SUB-CASE, print a word this detector could not see and exit 0 — so the
    # one guard built to catch "a missing fixture must not read as a pass" was
    # blind to all of them. The spellings in the tree: `[SKIP]` (first char is
    # `[`), lowercase `skip:`, `WARN`, `NOTE: … skipped`, `(skipped: …)` and
    # `[ OK ] … (SKIP the comparison…)`. The worst case was
    # `diskii_lss_smoke`, where 7 of 11 cases — including the two the project
    # pins its Disk II data-separator fixes with — `return true` on a missing
    # `roms/diskii_p6.rom` under a green "diskii_lss_smoke OK".
    #
    # `ctest` is excluded because its own progress lines carry the word
    # ("***Skipped" is scanConsole's job, and `N/M Test #K: name ... Skipped`
    # would double-report).
    # ANCHORED on purpose: a bare substring match also hits ctest's own
    # framing lines for a test whose NAME contains the word, and legitimate
    # output from a test ABOUT skipping (display_dirty_skip measures frame
    # skipping). So match the announcement shapes instead, case-insensitively.
    awk '
        /^[0-9]+\/[0-9]+ Testing: / { t = $3; next }
        {
            line = $0
            sub(/^[ \t]+/, "", line)
            low = tolower(line)
            # A count of nothing skipped ("0 skipped", "skipped 0", a
            # report line) is no skip; any other count is.
            gsub(/(^|[^0-9])0 skipped|skipped 0([^0-9]|$)/, " ", low)
            # Deliberately NOT a bare /\(skip/: a test is allowed to talk
            # about skipping (display_dirty_skip measures frame skipping and
            # signs off "OK (skip is bit-identical to full repaint)"). A test
            # announcing that it skipped SOMETHING says so at the start of the
            # line, or with the word "skipped".
            if (low ~ /^\[?[ \t]*skipp?(ed|ing)?([^a-z]|$)/ ||
                low ~ /\(skipped/ ||
                low ~ /(^|[^a-z_])skipped([^a-z_]|$)/ ||
                low ~ /: skip([^a-z_]|$)/ ||
                low ~ /^(warn|note)[^a-z].*skipp?(ed)?([^a-z]|$)/)
                print t "\t" line
        }
    ' "$1"
}
scanConsole() {  # scan <ctest console log> → "test<TAB>(ctest: Skipped)"
    awk '/\*\*\*Skipped/ { for (i = 1; i <= NF; ++i) if ($i ~ /^#[0-9]+:$/) { print $(i+1) "\t(ctest status: Skipped)"; break } }' "$1"
}

self_test() {
    local tmp here
    tmp=$(mktemp -d); trap 'rm -rf "$tmp"' RETURN
    here="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
    mkdir -p "$tmp/b/Testing/Temporary"
    L="$tmp/b/Testing/Temporary/LastTest.log"
    printf '1/2 Testing: alpha\nOutput:\nall good\nTest time =   0.1 sec\nTest Passed.\n' > "$L"
    bash "$here" "$tmp/b" >/dev/null || { echo "self-test FAILED: a clean log was refused"; exit 1; }
    echo '  ok: a clean log passes'
    printf '2/2 Testing: beta\nOutput:\n  SKIP: roms/x.rom not found\nTest Passed.\n' >> "$L"
    if bash "$here" "$tmp/b" >/dev/null; then echo "self-test FAILED: a printed SKIP passed"; exit 1; fi
    echo '  ok: a test that prints SKIP and passes is caught'
    printf '1/1 Testing: diskii_drives_off\nOutput:\nA (P6): roms/diskii_p6.rom absent, skipped\nTest Passed.\n' > "$L"
    if bash "$here" "$tmp/b" >/dev/null; then echo "self-test FAILED: a mid-line skipped passed"; exit 1; fi
    echo '  ok: a sub-case skip worded mid-line is caught'
    printf '1/1 Testing: char_rom_catalog\nOutput:\nchar_rom_catalog: skip ReActive glyph check\nTest Passed.\n' > "$L"
    if bash "$here" "$tmp/b" >/dev/null; then echo "self-test FAILED: a name: skip line passed"; exit 1; fi
    echo '  ok: a "name: skip" line is caught'
    printf '1/1 Testing: display_dirty_skip\nOutput:\nOK (skip is bit-identical to full repaint)\nTest Passed.\n' > "$L"
    bash "$here" "$tmp/b" >/dev/null || { echo "self-test FAILED: a test that talks about skipping was refused"; exit 1; }
    echo '  ok: a test that talks about skipping still passes'
    printf '1/2 Testing: alpha\nOutput:\nall good\nTest time =   0.1 sec\nTest Passed.\n' > "$L"
    printf '1/1 Testing: gamma\nOutput:\nall good\nTest Passed.\n' > "$L"
    printf '1/1 Test #7: gamma ..........***Skipped   0.01 sec\n' > "$tmp/console"
    if bash "$here" "$tmp/b" "$tmp/console" >/dev/null; then echo "self-test FAILED: a status skip passed"; exit 1; fi
    echo '  ok: a ctest ***Skipped status in the console log is caught'
    printf '1/1 Testing: iic_onboard_smartport_smoke\nOutput:\n  SKIP: POM2_TRACE_HDV non pose\nTest Passed.\n' > "$L"
    bash "$here" "$tmp/b" >/dev/null || { echo "self-test FAILED: an allowlisted skip was refused"; exit 1; }
    echo '  ok: an allowlisted skip passes'
    printf '1/1 Testing: crt_barrel_view\nOutput:\nSKIP: glfwInit failed (no display)\nTest Passed.\n' > "$L"
    printf '1/1 Test #198: crt_barrel_view ...***Skipped   0.00 sec\n' > "$tmp/console"
    bash "$here" "$tmp/b" "$tmp/console" >/dev/null || { echo "self-test FAILED: a host-dependent skip was refused in one of its two shapes"; exit 1; }
    echo '  ok: a host-dependent skip passes in both its shapes'
    printf '1/1 Testing: slirp_loopback_fence\nOutput:\nSKIP: built without libslirp\nTest Passed.\n' > "$L"
    printf '1/1 Test #7: slirp_loopback_fence ...***Skipped   0.00 sec\n' > "$tmp/console"
    if bash "$here" "$tmp/b" "$tmp/console" >/dev/null; then
        echo "self-test FAILED: a libslirp skip passed"; exit 1
    fi
    echo '  ok: the libslirp test must run'
    rm "$L"
    if bash "$here" "$tmp/b" >/dev/null 2>&1; then echo "self-test FAILED: a missing log passed"; exit 1; fi
    echo '  ok: no log is a failure'
    echo "check_ctest_skips: self-test passed"
}

if [ "${1:-}" = "--self-test" ]; then self_test; exit 0; fi

BUILD="${1:?usage: check_ctest_skips.sh <build-dir> [<ctest-console-log>] | --self-test}"
LOG="$BUILD/Testing/Temporary/LastTest.log"
[ -f "$LOG" ] || { echo "check_ctest_skips: $LOG not found — run ctest first" >&2; exit 2; }

bad=0
while IFS=$'\t' read -r test line; do
    [ -n "$test" ] || continue
    allowed=0
    while IFS=$'\t' read -r at frag; do
        [ -n "$at" ] || continue
        # A fragment of `*` allows the test whatever it printed: a host-
        # dependent skip shows up twice (its own SKIP line in LastTest.log,
        # ctest's status in the console), with different words.
        if [ "$at" = "$test" ] && { [ "$frag" = "*" ] || [[ "$line" == *"$frag"* ]]; }; then
            allowed=1
        fi
    done <<< "$ALLOW"
    [ "$allowed" = 1 ] && continue
    echo "SKIPPED  $test: $line"
    bad=1
done < <(scan "$LOG"; if [ -n "${2:-}" ]; then scanConsole "$2"; fi)

if [ "$bad" != 0 ]; then
    echo "check_ctest_skips: FAILED — a test skipped on a tree that carries its ROMs and media"
    exit 1
fi
echo "check_ctest_skips: no unexpected skips"
