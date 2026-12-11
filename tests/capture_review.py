"""Rebuild the three archive-review cases from pinned local media."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parents[1]
    master = root / "disks_5.4/dsk/dos33_master.dsk"
    choplifter = Path(os.environ.get("POM2_CHOPLIFTER_WOZ", root / "disks_5.4/Choplifter.woz"))
    if not master.exists() or not choplifter.exists():
        return 77
    with tempfile.TemporaryDirectory() as work:
        def review(name, data, filesystem, reference, oracle, expected):
            path = Path(work) / name
            path.write_bytes(data)
            subprocess.run([sys.executable, root / "tools/review_capture.py", path, "--filesystem", filesystem,
                            "--headless", sys.argv[1], "--reference-sha256", reference, *oracle], check=True)
            lines = Path(str(path) + ".pom2-review").read_text().splitlines()
            assert lines[:5] == ["POM2-CAPTURE-1", hashlib.sha256(data).hexdigest(), *expected], lines
            assert lines[5] == "Reference SHA-256: " + reference
            assert len(lines) == 7 and (not oracle or oracle[1] in lines[6])
            assert path.read_bytes() == data

        original = master.read_bytes()
        signature = hashlib.sha256(original).hexdigest()
        assert signature == "8380daae30c1a49ee3a2545dcbeffea4f8c54cb37493ed574d313881e68394c8"
        marker = ["--boot-text", "DOS VERSION 3.3  SYSTEM MASTER"]
        review("master.dsk", original, "dos-order", signature, [],
               ["Boot: untested", "Copy: matches-reference", "Filesystem: referenced-sectors-allocated"])
        damaged = bytearray(original)
        bitmap = 17 * 4096 + 0x38 + 17 * 4
        damaged[bitmap:bitmap + 2] = b"\xff\xff"
        damaged_signature = "124e6f7aed71f0695d09f6dc8486ec4210e9d2c34094ff755d085cb8c2e88978"
        review("damaged.dsk", damaged, "dos-order", damaged_signature, marker,
               ["Boot: matched-oracle", "Copy: matches-reference", "Filesystem: inconsistent"])
        review("raw.dsk", damaged, "raw", damaged_signature, marker,
               ["Boot: matched-oracle", "Copy: matches-reference", "Filesystem: raw-unassessed"])
        review("protected.woz", choplifter.read_bytes(), "dos-order",
               "18f50daf00fd4fdb1e706ce938f281b8086404a662a3c0871e51d115564cf2c7",
               ["--boot-frame-sha256", "e0d4ccb5bb9d5b0d40fc30372e4b98e7add44749ae126f946e8d39b732552e6e"],
               ["Boot: matched-oracle", "Copy: matches-reference", "Filesystem: unrecognized"])
        review("altered.dsk", damaged, "dos-order", signature, ["--boot-text", "UNEXPECTED MARKER"],
               ["Boot: oracle-missed", "Copy: differs-from-reference", "Filesystem: inconsistent"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
