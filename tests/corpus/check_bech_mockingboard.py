#!/usr/bin/env python3
# POM2 — GPL-3.0-or-later
"""Reproduce the six-voice VGM and 6522 IRQ checks from bech-t's demo disk."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
# bech-t/a2mock_sndlib build/a2mb-test.dsk at 80dc612e105fcac47aa960f47f8627a77717f77e
DISK_SHA256 = "2ddf64f661b6723f033d829d115453e0c39f6d13f47ec9e8efb57466b7d2bb21"
IIE_SHA256 = "c17bc38c75ba96c33a30c688a1efd60144811073423533fe7f8453cdd9457aab"
DISK_PROM_SHA256 = "de1e3e035878bab43d0af8fe38f5839c527e9548647036598ee6fe7ec74d2a7d"
# POM2 captures both AYs, including sample positions, at 44.1 kHz.
SIX_VOICE_VGM_SHA256 = "1e6be47784deca1b1448ee1d714e5ec329f2782e8ea2260e83ad48f9580d1b2f"


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_inputs(args):
    for path, expected in (
        (args.disk, DISK_SHA256),
        (args.rom, IIE_SHA256),
        (args.prom, DISK_PROM_SHA256),
    ):
        actual = sha256(path)
        if actual != expected:
            raise ValueError(f"{path}: SHA-256 {actual}, expected {expected}")


def run_demo(args, disk, menu_choice, *extra):
    result = subprocess.run(
        [
            str(args.headless.resolve()), "--iie", "--no-setup",
            "--rom", str(args.rom.resolve()), "--prom", str(args.prom.resolve()),
            "--disk", str(disk), "--mockingboard", "4", "--ay-voicing", "8910",
            "--type", "9:1", "--type", "13:4", "--type", f"20:{menu_choice}",
            "--frames", "2000", "--screen-text", *extra,
        ],
        cwd=ROOT, env={**os.environ, "POM2_MEDIA_WRITE_DEFAULT": "protected"},
        capture_output=True, encoding="utf-8", errors="replace", timeout=60,
    )
    if result.returncode:
        raise ValueError(f"pom2_headless exited with {result.returncode}\n{result.stderr}")
    return result.stdout


def check_demo(args):
    check_inputs(args)
    with tempfile.TemporaryDirectory(prefix="pom2-bech-mockingboard-") as directory:
        disk = Path(directory) / "a2mb-test.dsk"
        shutil.copyfile(args.disk, disk)
        trace = Path(directory) / "six-voices.vgm"
        voices = run_demo(args, disk, "2", "--vgm", str(trace))
        if "voie 0  (AY #1)" not in voices or "voie 5  (AY #2)" not in voices:
            raise ValueError(f"The demo did not reach both AYs\n{voices}")
        actual = sha256(trace)
        if actual != SIX_VOICE_VGM_SHA256:
            raise ValueError(
                f"Six-voice VGM SHA-256 {actual}, expected {SIX_VOICE_VGM_SHA256}"
            )

        timer = run_demo(args, disk, "3")
        counters = re.search(r"ticks\s+(\d+)\s+hook\s+\d+\s+perdus\s+(\d+)", timer)
        if ("mode IRQ obtenu (latch 20408)" not in timer or not counters
                or not 640 <= int(counters[1]) <= 680 or int(counters[2]) != 0):
            raise ValueError(f"The demo did not sustain its 50 Hz IRQ without losses\n{timer}")
        print(f"Mockingboard: six-voice VGM matches; {counters[1]} ticks, 0 lost")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disk", type=Path, help="published a2mb-test.dsk")
    parser.add_argument("--headless", type=Path, default=ROOT / "build/pom2_headless")
    parser.add_argument("--rom", type=Path, default=ROOT / "roms/apple2e.rom")
    parser.add_argument("--prom", type=Path, default=ROOT / "roms/disk2.rom")
    args = parser.parse_args()
    try:
        check_demo(args)
    except (OSError, subprocess.SubprocessError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
