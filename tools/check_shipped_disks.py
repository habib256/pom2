#!/usr/bin/env python3
"""Check an extracted desktop package against the repository's disk inventory."""
import hashlib
from pathlib import Path
import sys


def verify(directory):
    manifest = Path(__file__).resolve().parents[1] / "packaging/disks/SHA256SUMS.txt"
    entries = manifest.read_text(encoding="utf-8").splitlines()
    if not entries:
        raise ValueError("Empty bundled disk inventory")
    for line in entries:
        expected, name = line.split(maxsplit=1)
        disk = directory / name
        actual = hashlib.sha256(disk.read_bytes()).hexdigest()
        if actual != expected:
            raise ValueError(f"{disk}: expected {expected}, got {actual}")
    print(f"Verified {len(entries)} shipped disks in {directory}")


if __name__ == "__main__":
    verify(Path(sys.argv[1]))
