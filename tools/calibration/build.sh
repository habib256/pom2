#!/bin/sh
# POM2 Apple II Emulator — build the calibration disks (docs/calibration_disk.md
# for the //e, docs/calibration_disk_iic.md for the //c).
# Copyright (C) 2026 VERHILLE Arnaud
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   tools/calibration/build.sh [--update] [--check] [OUTDIR]
#
# The //e disk: patterns.py -> patterns.inc + patterns.md, ca65 + ld65 ->
# calib.bin, and, when the build tree has pom2_disk, calib.dsk (loaded at
# $4000, entered at $6000).
# The //c disk: patterns_iic.py -> patterns_iic.inc + patterns_iic.md ->
# calib_iic.bin -> calib_iic.dsk (loaded at $0C00, entered at $6000).
# pom2_disk boot: POM2's own loader, no Apple code. OUTDIR defaults to
# build/calibration.
#
# The builds are deterministic: the same sources give the same bytes. The
# committed tools/calibration/calib_payload.bin and calib_iic_payload.bin
# are the build products the ctests `calibration_disk` and
# `calibration_disk_iic` boot (a build tree need not have ca65):
#   --check   fail if a fresh build differs from its committed payload (the
#             ctest `calibration_payload_current`, registered when ca65 is found;
#             the Linux CI leg installs Ubuntu's cc65 for it). The payloads were
#             built with ca65 V2.18 and checked against it; the check prints
#             the version it used, so a mismatch that is only a different
#             assembler says so;
#   --update  copy the fresh builds over them.
# No ca65/ld65/python3: a clean skip (status 0, a message), nothing written.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
update=0
checkonly=0
out=""
for a in "$@"; do
    case "$a" in
        --update) update=1 ;;
        --check)  checkonly=1 ;;
        -*) echo "usage: $0 [--update] [--check] [OUTDIR]" >&2; exit 1 ;;
        *) out=$a ;;
    esac
done
[ -n "$out" ] || out="$root/build/calibration"

for tool in python3 ca65 ld65; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "calibration disk: $tool not found — skipped (the committed" \
             "payloads in tools/calibration/ are unchanged)"
        exit 0
    fi
done

mkdir -p "$out"
[ "$checkonly" = 1 ] && echo "calibration disk: $(ca65 --version 2>&1 | head -n 1)"
# -B: the generators import each other; no __pycache__ in the source tree
python3 -B "$here/patterns.py" "$out" >/dev/null
ca65 -I "$here" -I "$out" -o "$out/calib.o" -l "$out/calib.lst" "$here/calib_iie.s"
ld65 -C "$here/calib.cfg" -o "$out/calib.bin" -m "$out/calib.map" "$out/calib.o"
python3 -B "$here/patterns_iic.py" "$out" >/dev/null
ca65 -I "$here" -I "$out" -o "$out/calib_iic.o" -l "$out/calib_iic.lst" "$here/calib_iic.s"
ld65 -C "$here/calib_iic.cfg" -o "$out/calib_iic.bin" -m "$out/calib_iic.map" "$out/calib_iic.o"

status=0
for pair in "calib.bin:calib_payload.bin" "calib_iic.bin:calib_iic_payload.bin"; do
    fresh="$out/${pair%%:*}"
    committed="$here/${pair#*:}"
    if [ -f "$committed" ] && cmp -s "$fresh" "$committed"; then
        same=1
    else
        same=0
    fi
    if [ "$update" = 1 ] && [ "$same" = 0 ]; then
        cp "$fresh" "$committed"
        echo "calibration disk: tools/calibration/${pair#*:} updated"
        same=1
    fi
    if [ "$checkonly" = 1 ]; then
        if [ "$same" = 1 ]; then
            echo "calibration disk: ${pair#*:} matches its sources"
        else
            echo "calibration disk: ${pair#*:} is NOT the build of the sources;" \
                 "run tools/calibration/build.sh --update" >&2
            status=1
        fi
    elif [ "$same" = 0 ]; then
        echo "calibration disk: warning: ${pair#*:} differs from this build" \
             "(--update to refresh it)" >&2
    fi
done
[ "$checkonly" = 1 ] && exit $status

disk=""
for cand in "$root/build/pom2_disk" "$root/build/Release/pom2_disk"; do
    [ -x "$cand" ] && disk=$cand && break
done
if [ -n "$disk" ]; then
    "$disk" boot "$out/calib.dsk" "$out/calib.bin" --load 4000 --entry 6000 --force
    "$disk" boot "$out/calib_iic.dsk" "$out/calib_iic.bin" --load 0C00 --entry 6000 --force
    python3 -B "$here/package.py" "$out"
else
    echo "calibration disk: no pom2_disk in build/ — calib.bin and calib_iic.bin only" \
         "(cmake --build build --target pom2_disk)"
fi
echo "calibration disk: $out"
