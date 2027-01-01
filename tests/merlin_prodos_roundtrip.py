"""Exercise Merlin Pro 2.33's Load, List and Save on a private disk copy."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import peripheral_media


def main():
    source = peripheral_media.find("POM2_MERLIN_PRO_DISK")
    if not source:
        return 77
    if hashlib.sha256(Path(source).read_bytes()).hexdigest() != (
        "90ddc687d78373b034b0576badee5f46ef6c0ad74e232acdf04fd171d418b9dc"
    ):
        raise ValueError("Expected Merlin Pro 2.33 side A in DOS sector order")
    prodos, headless = sys.argv[1:]
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "Merlin.dsk"
        raw = Path(tmp) / "original"
        saved = Path(tmp) / "saved"
        shutil.copyfile(source, disk)
        subprocess.run([prodos, "--raw", disk, "get", "SOURCE/PI.NAMES.S", raw], check=True)
        subprocess.run([prodos, "--raw", "-t", "TXT", disk, "put", raw, "SOURCE/POM2.S"], check=True)
        boot = [headless, "--no-setup", "--iie", "--disk", disk, "--screen-text",
                "--type", "9:L", "--type", r"11:SOURCE/POM2\r"]
        listing = subprocess.check_output(boot + ["--type", r"16:L\r", "--cycles", "20000000"],
                                          text=True)
        if "Source file for linking name" not in listing or "/MERLIN/PI/NAMES" not in listing:
            raise RuntimeError(listing)
        env = dict(os.environ, POM2_MEDIA_WRITE_DEFAULT="writable")
        screen = subprocess.check_output(boot + ["--type", r"16:Q\r", "--type", "19:S",
                                         "--type", r"21:SOURCE/COPY\r", "--cycles", "60000000"],
                                         env=env, text=True)
        subprocess.run([prodos, "--raw", disk, "get", "SOURCE/COPY.S", saved], check=True)
        original = raw.read_bytes()
        if (len(original) != 459 or hashlib.sha256(original).hexdigest() !=
                "bbfe3355c75e112e96cfb5ccfbbb219696296ca429ddcee6b9854fb20e25ec52"
                or original != saved.read_bytes()):
            raise RuntimeError("Merlin's saved source differs from the original\n" + screen)
    return 0


if __name__ == "__main__":
    sys.exit(main())
