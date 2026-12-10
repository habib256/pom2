"""Create a file through Apple firmware and BASIC.SYSTEM, then cold-boot and read it."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main():
    prodos, headless, card = sys.argv[1:]
    root = Path(__file__).resolve().parents[1]
    default = root / "disks_5.4/dsk/ProDOS_2_4_3.po"
    source = Path(os.environ.get("POM2_SCSI_PRODOS_DISK", default))
    if card == "scsi" and not (os.environ.get("POM2_SCSI_ROM") or
                               (root / "roms/341-0437-a.bin").exists()):
        return 77
    if card == "superdrive" and not (os.environ.get("POM2_SUPERDRIVE_ROM") or
                                     (root / "roms/341-0438-a.bin").exists()):
        return 77
    if not source.exists() and source == default:
        return 77
    if hashlib.sha256(source.read_bytes()).hexdigest() != (
        "1856e66e42eb4575e069ff6e84b47bd2d6ddffcfb2c9c6324e7afbf471a627d0"
    ):
        raise ValueError("Expected the SPACE.TRIP ProDOS volume")
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "guest.po"
        shutil.copyfile(source, disk)
        # Start BASIC.SYSTEM directly and free room on the full original disk.
        for name in ("BITSY.BOOT", "QUIT.SYSTEM", "COPYIIPLUS.8.4"):
            subprocess.run([prodos, disk, "rm", name], check=True)
        if card == "superdrive":
            # Keep the 280-block filesystem, on a physical 800 KiB GCR medium.
            with disk.open("ab") as out:
                out.truncate(819200)
        option = {"scsi": "--scsi-hd", "superdrive": "--superdrive-800"}[card]
        boot = [headless, "--no-setup", "--iie", option, disk, "--cycles", "20000000",
                "--screen-text", "--type"]
        env = dict(os.environ, POM2_MEDIA_WRITE_DEFAULT="writable")
        data = b"SCSI"
        keys = "".join(fr"POKE {8192+i},{v}\r" for i, v in enumerate(data))
        subprocess.run(boot + ["8:" + keys + r"BSAVE PROOF,A8192,L4\r"], env=env, check=True)
        extracted = Path(tmp) / "proof.bin"
        subprocess.run([prodos, "--raw", disk, "get", "PROOF", extracted], check=True)
        if extracted.read_bytes() != data:
            raise RuntimeError("BSAVE did not persist the four bytes on the disk image")
        # CHR$ and PEEK read a different address in a new emulator process.
        expr = ";".join(f"CHR$(PEEK({12288+i}))" for i in range(len(data)))
        listing = subprocess.check_output(boot + [r"8:BLOAD PROOF,A12288\r" + "PRINT " + expr + r"\r"],
                                          text=True, env=dict(env, POM2_MEDIA_WRITE_DEFAULT="protected"))
        if "SCSI" not in listing.splitlines():
            raise RuntimeError(listing)
    return 0


if __name__ == "__main__":
    sys.exit(main())
