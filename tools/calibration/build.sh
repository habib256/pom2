#!/bin/sh
# POM2 Apple II Emulator — build the calibration disk (docs/calibration_disk.md).
# Copyright (C) 2026 VERHILLE Arnaud
# SPDX-License-Identifier: GPL-3.0-or-later
#
#   tools/calibration/build.sh [--update] [--check] [OUTDIR]
#
# patterns.py -> patterns.inc + patterns.md, ca65 + ld65 -> calib.bin, and,
# when the build tree has pom2_disk, calib.dsk (pom2_disk boot: POM2's own
# loader, no Apple code). OUTDIR defaults to build/calibration.
#
# The build is deterministic: the same sources give the same bytes. The
# committed tools/calibration/calib_payload.bin is the build product the
# ctest `calibration_disk` boots (CI has no ca65):
#   --check   fail if the fresh calib.bin differs from it (the ctest
#             `calibration_payload_current`, registered when ca65 is found);
#   --update  copy the fresh calib.bin over it.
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
             "tools/calibration/calib_payload.bin is unchanged)"
        exit 0
    fi
done

mkdir -p "$out"
python3 "$here/patterns.py" "$out" >/dev/null
ca65 -I "$here" -I "$out" -o "$out/calib.o" -l "$out/calib.lst" "$here/calib_iie.s"
ld65 -C "$here/calib.cfg" -o "$out/calib.bin" -m "$out/calib.map" "$out/calib.o"

committed="$here/calib_payload.bin"
if cmp -s "$out/calib.bin" "$committed"; then
    same=1
else
    same=0
fi
if [ "$update" = 1 ] && [ "$same" = 0 ]; then
    cp "$out/calib.bin" "$committed"
    echo "calibration disk: tools/calibration/calib_payload.bin updated"
    same=1
fi
if [ "$checkonly" = 1 ]; then
    if [ "$same" = 1 ]; then
        echo "calibration disk: calib_payload.bin matches its sources"
        exit 0
    fi
    echo "calibration disk: calib_payload.bin is NOT the build of the sources;" \
         "run tools/calibration/build.sh --update" >&2
    exit 1
fi
[ "$same" = 1 ] || echo "calibration disk: warning: calib_payload.bin differs from" \
                        "this build (--update to refresh it)" >&2

disk=""
for cand in "$root/build/pom2_disk" "$root/build/Release/pom2_disk"; do
    [ -x "$cand" ] && disk=$cand && break
done
if [ -n "$disk" ]; then
    "$disk" boot "$out/calib.dsk" "$out/calib.bin" --load 6000 --force
else
    echo "calibration disk: no pom2_disk in build/ — calib.bin only" \
         "(cmake --build build --target pom2_disk)"
fi
echo "calibration disk: $out"
