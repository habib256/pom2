"""Catalogs from the shipped A2FileCmd XL release, DiskCopy and nibble 2IMG files."""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def main():
    tool = Path(sys.argv[1]).resolve()
    xl = Path(__file__).resolve().parents[1] / "hdv/A2FILECMD-PRODOS-XL-65C02-enhanced-1.0.2mg"

    def inspect(*args, ok=True):
        result = subprocess.run([tool, "inspect", *args], capture_output=True)
        assert (result.returncode == 0) == ok, (args, result.stderr)
        return (result.stdout + result.stderr).decode()

    before = hashlib.sha256(xl.read_bytes()).digest()
    members = {
        "DISKS/TINY.PO": ("TINY (ProDOS)", "INSIDE/DEEP"),
        "DISKS/DOS33.DSK": ("DOS 3.3", "GREETINGS"),
        "DISKS/CPM.PO": ("CP/M", "0/HELLO.TXT"),
        "DISKS/PASCAL.PO": ("(Pascal)", "HELLO.TEXT"),
        "DISKS/CLIPART.DSK": ("DOS 3.3", "COPY ITS PAGES WITH NRCLIP (unreadable)"),
        "MOVIES/TAKE1.DSK": ("DOS 3.3", "MV.DEMO"),
    }
    with tempfile.TemporaryDirectory() as work:
        for path, expected in members.items():
            extracted = Path(work) / Path(path).name
            subprocess.run([tool, "extract", xl, "DEMO/" + path, extracted], check=True)
            listing = inspect(extracted)
            assert all(text in listing for text in expected), listing
    inspect(xl, "DEMO/DISKS/TINY.PO", ok=False)
    assert hashlib.sha256(xl.read_bytes()).digest() == before

    with tempfile.TemporaryDirectory() as work:
        nib = Path(work) / "volume.nib"
        subprocess.run([tool, "new", nib, "--prodos", "--name", "NIB.TEST"], check=True)
        listing = inspect(nib)
        assert "NIB.TEST (ProDOS)" in listing
        data = nib.read_bytes()
        for width, extension in ((6656, ".2mg"), (6384, ".2img")):
            # Both track sizes hold the same sectors. The formatter fills
            # the unused tail of each track with sync bytes.
            payload = b"".join(data[start:start + width] for start in range(0, len(data), 6656))
            header = bytearray(96)
            header[:8] = b"2IMGPOM2"
            struct.pack_into("<HHI", header, 8, 64, 1, 2)
            struct.pack_into("<II", header, 24, len(header), len(payload))
            wrapped = nib.with_suffix(extension)
            wrapped.write_bytes(header + payload + b"trailer")
            assert inspect(wrapped) == listing
            wrapped.write_bytes(header + payload[:-1])
            assert "outside the file" in inspect(wrapped, ok=False)

    with tempfile.TemporaryDirectory() as work:
        image = Path(work) / "volume.po"
        subprocess.run([tool, "new", image, "--prodos", "--name", "CATALOG", "--blocks", "1600"], check=True)
        payload = image.read_bytes()
        header = bytearray(84)
        checksum = 0
        for (word,) in struct.iter_unpack(">H", payload):
            checksum = (checksum + word) & 0xffffffff
            checksum = (checksum >> 1) | ((checksum & 1) << 31)
        struct.pack_into(">IIII4B", header, 64, len(payload), 0, checksum, 0, 1, 0x24, 1, 0)
        for extension in ("dc", "dc42", "image"):
            wrapped = image.with_suffix("." + extension)
            wrapped.write_bytes(header + payload)
            assert "CATALOG (ProDOS)" in inspect(wrapped)
        header[72] ^= 1
        wrapped.write_bytes(header + payload)
        assert "checksum" in inspect(wrapped, ok=False)


if __name__ == "__main__":
    main()
