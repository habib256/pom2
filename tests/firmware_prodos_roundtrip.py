"""Create a file through Apple firmware and BASIC.SYSTEM, then cold-boot and read it."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def profile_last_sector(prodos, disk, last):
    # BIN loaded at $6000. Call the Apple ROM block driver at $C7EA with
    # the standard $42..$47 parameter area, outside the 280-block volume.
    code = bytearray()
    for address, value in ((0x43, 0x70), (0x44, 0), (0x45, 0x62),
                           (0x46, last & 255), (0x47, last >> 8)):
        code.extend([0xa9, value, 0x85, address])
    parameters = bytes(code)
    # Fill two pages, write, clear, read. Save both ROM status bytes.
    code.extend([0xa2,0, 0x8a, 0x9d,0,0x62, 0x9d,0,0x63, 0xe8, 0xd0,0xf6])
    code.extend([0xa9,2, 0x85,0x42, 0x20,0xea,0xc7, 0x8d,0,0x61])
    code.extend([0xa2,0, 0xa9,0, 0x9d,0,0x62, 0x9d,0,0x63, 0xe8, 0xd0,0xf7])
    code.extend(parameters)
    code.extend([0xa9,1, 0x85,0x42, 0x20,0xea,0xc7, 0x8d,1,0x61, 0x60])
    program = disk.parent / "last.bin"
    program.write_bytes(code)
    subprocess.run([prodos, "--raw", "-t", "BIN", "-a", "6000", disk, "put", program, "LAST"], check=True)


def main():
    prodos, headless, card = sys.argv[1:]
    root = Path(__file__).resolve().parents[1]
    default = root / "disks_5.4/dsk/ProDOS_2_4_3.po"
    source = Path(os.environ.get("POM2_SCSI_PRODOS_DISK", default))
    if card in ("profile5", "profile10"):
        name = "341-0271-a.bin" if card == "profile5" else "341-0299-b.bin"
        rom = Path(os.environ.get("POM2_" + card.upper() + "_ROM", root / "roms" / name))
        if not rom.exists():
            return 77
        expected = {"profile5": "6cfb995ff58ac3414fdd9f905563e1c9d57bf8fc4066c08c2480a24538897ae3",
                    "profile10": "b920145fb5999e35d73c1b861d770c7f02d96eb773ccb8de2b8491c6ca3272e2"}
        if hashlib.sha256(rom.read_bytes()).hexdigest() != expected[card]:
            raise ValueError(f"Unexpected {card} firmware")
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
        if card in ("profile5", "profile10"):
            blocks = 9728 if card == "profile5" else 19456
            profile_last_sector(prodos, disk, blocks - 1)
            with disk.open("ab") as out:
                out.truncate(512 * blocks)
        option = {"profile5": "--profile5", "profile10": "--profile10", "scsi": "--scsi-hd", "superdrive": "--superdrive-800"}[card]
        boot = [headless, "--no-setup", "--iie", option, disk, "--cycles", "20000000",
                "--screen-text", "--type"]
        if card in ("profile5", "profile10"):
            boot[1:1] = ["--profile-ready-cycles", "250000"]
        env = dict(os.environ, POM2_MEDIA_WRITE_DEFAULT="writable")
        data = b"SCSI"
        keys = "".join(fr"POKE {8192+i},{v}\r" for i, v in enumerate(data))
        keys += r"BSAVE PROOF,A8192,L4\r"
        if card in ("profile5", "profile10"):
            keys += r"CREATE PROFILEDIR,TDIR\rBRUN LAST\r"
            keys += r'PRINT "STATUS";PEEK(24832);PEEK(24833);PEEK(25599)\r'
        screen = subprocess.check_output(boot + ["8:" + keys], env=env, text=True)
        if card in ("profile5", "profile10"):
            with disk.open("rb") as source_disk:
                source_disk.seek((blocks - 1) * 512)
                if source_disk.read() != bytes(range(256)) * 2:
                    raise RuntimeError("incorrect data in final physical sector")
            if "STATUS00255" not in screen.splitlines():
                raise RuntimeError(screen)
            catalog = subprocess.check_output([prodos, disk, "ls"], text=True)
            if "PROFILEDIR" not in catalog:
                raise RuntimeError(catalog)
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
