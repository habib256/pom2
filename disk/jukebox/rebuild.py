"""Reassemble the bootable player, retaining the collection on tracks 3–34."""
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
IMAGE = HERE.parents[1] / "disks_5.4" / "AtariST Collection for Apple II Mockinboard.dsk"


def main():
    original = IMAGE.read_bytes()
    if len(original) != 35 * 4096:
        raise ValueError("Expected a 35-track disk")
    with tempfile.TemporaryDirectory(dir=IMAGE.parent) as temp:
        work = Path(temp)
        subprocess.run(["ca65", "player.s", "-o", work / "player.o"], cwd=HERE, check=True)
        subprocess.run(["ld65", "-C", HERE / "link.cfg", "-o", work / "player",
                        work / "player.o", "none.lib"], check=True)
        if (work / "player").stat().st_size > 8192:
            raise ValueError("Player would overlap music on track 3")
        boot = work / "boot.dsk"
        subprocess.run([HERE.parents[1] / "build/pom2_disk", "boot", boot,
                        work / "player"], check=True)
        image = boot.read_bytes()
        if image[0xe0:0xf0] != original[0xe0:0xf0]:
            raise ValueError("Disk loader sector order differs from music packing")
        boot.write_bytes(image[:3 * 4096] + original[3 * 4096:])
        boot.replace(IMAGE)


if __name__ == "__main__":
    main()
