#!/usr/bin/env python3
"""Record independent Disk II boot, reference-copy and DOS allocation checks."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


def dos_allocation(image):
    """Check referenced sectors on 35-track DOS-order images, including cross-links."""
    if len(image) != 35 * 16 * 256:
        return "unrecognized"
    vtoc = image[17 * 4096:17 * 4096 + 256]
    if vtoc[0x34:0x38] != bytes([35, 16, 0, 1]) or vtoc[0x27] != 122:
        return "unrecognized"
    owned = set()

    def claim(track, sector):
        if track >= 35 or sector >= 16 or (track, sector) in owned:
            raise ValueError("invalid or shared sector")
        owned.add((track, sector))
        if vtoc[0x38 + track * 4 + int(sector < 8)] & (1 << (sector % 8)):
            raise ValueError("referenced sector is free")
        start = (track * 16 + sector) * 256
        return image[start:start + 256]

    try:
        claim(17, 0)
        track, sector = vtoc[1:3]
        if not track:
            return "inconsistent"
        while track:
            catalog = claim(track, sector)
            for offset in range(11, 256, 35):
                t, s = catalog[offset:offset + 2]
                if t in (0, 255):
                    continue
                while (t, s) != (0, 0):
                    pairs = claim(t, s)
                    for i in range(12, 256, 2):
                        if pairs[i] or pairs[i + 1]:
                            claim(pairs[i], pairs[i + 1])
                    t, s = pairs[1:3]
            track, sector = catalog[1:3]
    except ValueError:
        return "inconsistent"
    return "referenced-sectors-allocated"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--headless", default="pom2_headless")
    parser.add_argument("--reference-sha256", help="expected SHA-256 from the source image")
    parser.add_argument("--filesystem", choices=["dos-order", "raw"], required=True)
    boot = parser.add_mutually_exclusive_group()
    boot.add_argument("--boot-text", help="expected nonempty text after booting an Apple IIe")
    boot.add_argument("--boot-frame-sha256", help="expected SHA-256 of the entire P6 frame")
    parser.add_argument("--cycles", type=int, default=20_000_000)
    args = parser.parse_args()
    for value in (args.reference_sha256, args.boot_frame_sha256):
        if value is not None and not re.fullmatch("[0-9a-f]{64}", value):
            parser.error("expected a lowercase SHA-256")
    if args.boot_text and len(args.boot_text.encode()) > 120:
        parser.error("boot text must fit in 120 bytes")
    if args.cycles <= 0 or args.boot_text == "":
        parser.error("boot verification requires positive cycles and a nonempty marker")
    with args.image.open("rb") as source:
        size = os.fstat(source.fileno()).st_size
        if not 0 < size <= 64 * 1024 * 1024:
            parser.error("expected an image of at most 64 MiB")
        image = source.read(size + 1)
        if len(image) != size:
            parser.error("image length changed during review")
    signature = digest(image)
    capture = "no-reference"
    if args.reference_sha256:
        capture = "matches-reference" if signature == args.reference_sha256 else "differs-from-reference"
    filesystem = dos_allocation(image) if args.filesystem == "dos-order" else "raw-unassessed"
    boot_status = "untested"
    if args.boot_text or args.boot_frame_sha256:
        with tempfile.TemporaryDirectory() as work:
            scratch = Path(work) / ("disk" + args.image.suffix)
            scratch.write_bytes(image)
            frame = Path(work) / "screen.ppm"
            proc = subprocess.run([args.headless, "--no-setup", "--iie", "--disk", str(scratch),
                                   "--cycles", str(args.cycles), "--screen-text", "--screenshot", str(frame)],
                                  check=True, stdout=subprocess.PIPE)
            matched = (args.boot_text.encode() in proc.stdout if args.boot_text else
                       digest(frame.read_bytes()) == args.boot_frame_sha256)
            boot_status = "matched-oracle" if matched else "oracle-missed"
    report = f"POM2-CAPTURE-1\n{signature}\nBoot: {boot_status}\nCopy: {capture}\nFilesystem: {filesystem}\n"
    report += f"Reference SHA-256: {args.reference_sha256 or 'none'}\n"
    if args.boot_text or args.boot_frame_sha256:
        oracle = json.dumps(args.boot_text) if args.boot_text else args.boot_frame_sha256
        report += f"Apple IIe at {args.cycles} cycles: {oracle}\n"
    else:
        report += "No boot oracle supplied.\n"
    if digest(args.image.read_bytes()) != signature:
        raise RuntimeError("image changed while being reviewed")
    with tempfile.NamedTemporaryFile(mode="w", dir=args.image.parent, delete=False) as out:
        out.write(report)
    try:
        os.replace(out.name, str(args.image) + ".pom2-review")
    finally:
        Path(out.name).unlink(missing_ok=True)
    print(report, end="")


if __name__ == "__main__":
    main()
