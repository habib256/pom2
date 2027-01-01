"""Read-only extraction against CiderPress II 1.2.0 (payload or raw as appropriate).
STORY.Z3 uses https://eblong.com/infocom/gamefiles/zork1-r88-s840726.z3.
"""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import peripheral_media


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    disk = Path(sys.argv[1]).resolve()
    root = Path(__file__).resolve().parents[1]
    fixtures = json.loads(Path(__file__).with_suffix(".json").read_text())
    with tempfile.TemporaryDirectory() as work:
        output = Path(work) / "file.bin"
        for item in fixtures:
            image = peripheral_media.find(item["env"]) or root / item.get("local", "missing")
            if not image.is_file():
                print(f'Missing {item["env"]}', file=sys.stderr)
                return 77
            before = digest(image)
            assert before == item["sha256"], image
            listing = subprocess.check_output([disk, "inspect", image]).decode()
            assert item["format"] in listing, listing
            for name, expected in item["files"].items():
                assert name in listing, name
                subprocess.run([disk, "extract", image, name, output], check=True)
                assert digest(output) == expected, name
                output.unlink()
            if "unreadable" in item:
                name = item["unreadable"]
                assert name + " (unreadable)" in listing, listing
                assert subprocess.run([disk, "extract", image, name, output]).returncode != 0
                assert not output.exists()
            # Damage only a temporary copy. These mistakes must never generate
            # plausible files by following a cycle or guessing the second volume.
            data = bytearray(image.read_bytes())
            if item["format"] == "Infocom":
                data[4*4096 + 200] ^= 1
            elif item["format"] == "Gutenberg":
                directory = (17*16 + 7)*256
                data[directory+4:directory+6] = bytes([17, 7])
            elif item["format"] in ("AmDOS", "UniDOS", "OzDOS"):
                offset = (17*32)*512 if item["format"] == "OzDOS" else 409600 + (17*32)*256
                data[offset+0x34] = 0
            else:
                data = None
            if data is not None:
                damaged = Path(work) / ("damaged" + image.suffix)
                damaged.write_bytes(data)
                result = subprocess.run([disk, "inspect", damaged], capture_output=True)
                assert result.returncode != 0, (image, result.stdout)
            assert digest(image) == before, image
    return 0


if __name__ == "__main__":
    sys.exit(main())
