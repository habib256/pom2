"""Wizardry 2.1: same 560 sectors, two angular layouts, one protection check."""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

import peripheral_media

SOURCE_SHA = "ef412f6871bf0f90918d7d06a91123df004bfc60ac7e3e6ae65c19ae78946c04"
SECTORS_SHA = "c22cbca251a7229ab9b348984743b073143747a97020e2728c0a9410a6fb05ee"
ADDRESS = f"{0xd5aa96:024b}"
DATA = f"{0xd5aaad:024b}"
GCR = bytes.fromhex("96979a9b9d9e9fa6 a7abacadaeafb2b3 b4b5b6b7b9babbbc bdbebfcbcdcecfd3 "
                    "d6d7d9dadbdcddde dfe5e6e7e9eaebec edeeeff2f3f4f5f6 f7f9fafbfcfdfeff")


def tracks(image):
    # The source digest pins this WOZ2. TMAP maps full tracks to TRKS descriptors.
    chunks = {}
    i = 12
    while i < len(image):
        tag, size = struct.unpack_from("<4sI", image, i)
        chunks[tag] = i + 8
        i += 8 + size
    for track in range(35):
        record = image[chunks[b"TMAP"] + 4 * track]
        block, capacity, count = struct.unpack_from("<HHI", image, chunks[b"TRKS"] + 8 * record)
        start = block * 512
        size = (count + 7) // 8
        if not 0 < size <= capacity * 512:
            raise ValueError(f"bad track {track}")
        bits = "".join(f"{byte:08b}" for byte in image[start:start + size])[:count]
        yield track, start, size, bits


def sectors(track, bits):
    circular = bits + bits
    pos = circular.find(ADDRESS)
    found = {}
    while 0 <= pos < len(bits):
        field = [int(circular[pos+i:pos+i+8], 2) for i in range(24, 88, 8)]
        volume, number, sector, check = [((a << 1) | 1) & b for a, b in zip(field[::2], field[1::2])]
        if number == track and sector < 16 and check == volume ^ track ^ sector:
            data = circular.find(DATA, pos + 88, pos + 2048)
            if data < 0 or sector in found:
                raise ValueError(f"missing or duplicate field on track {track} sector {sector}")
            data += 24
            accum = 0
            decoded = []
            for _ in range(343):
                # Disk II shifts until bit 7 is set. A zero at a nibble boundary
                # prolongs that byte without changing the recovered data.
                data = circular.index("1", data)
                accum ^= GCR.index(int(circular[data:data+8], 2))
                data += 8
                decoded.append(accum)
            if accum:
                raise ValueError(f"GCR checksum mismatch on track {track} sector {sector}")
            reverse = (0, 2, 1, 3)
            payload = bytes((decoded[86+i] << 2) | reverse[(decoded[i%86] >> (2*(i//86))) & 3]
                            for i in range(256))
            found[sector] = (pos, payload)
        pos = circular.find(ADDRESS, pos + 1)
    if len(found) != 16:
        raise ValueError(f"track {track} contains only {len(found)} sectors")
    return found[0][0], b"".join(found[i][1] for i in range(16))


def layouts(source):
    measured, control = bytearray(source), bytearray(source)
    for track, start, size, bits in tracks(source):
        angle, _ = sectors(track, bits)
        zero = bits[angle:] + bits[:angle]
        original = zero[-angle:] + zero[:-angle] if angle else zero
        # Change only the tracks involved in the protection measurement.
        for image, stream in ((measured, original), (control, zero if 10 <= track <= 14 else original)):
            image[start:start+size] = int(stream.ljust(size*8, "0"), 2).to_bytes(size, "big")
    for image in (measured, control):
        struct.pack_into("<I", image, 8, zlib.crc32(image[12:]))
    if measured == control:
        raise ValueError("the control did not change track alignment")
    return measured, control


def main():
    source = peripheral_media.find("POM2_WIZARDRY_WOZ")
    if not source:
        return 77
    raw = Path(source).read_bytes()
    if hashlib.sha256(raw).hexdigest() != SOURCE_SHA:
        raise ValueError("expected Wizardry 2.1 (22-JAN-82), woz-a-day boot disk")
    with tempfile.TemporaryDirectory() as work:
        for index, image in enumerate(layouts(raw)):
            disk = Path(work) / ("measured.woz" if index == 0 else "control.woz")
            disk.write_bytes(image)
            payload = b"".join(sectors(t, bits)[1] for t, _, _, bits in tracks(disk.read_bytes()))
            digest = hashlib.sha256(payload).hexdigest()
            print(disk.name, len(payload), digest, flush=True)
            if digest != SECTORS_SHA:
                raise ValueError(f"decoded sector data changed in {disk.name}")
            boot = [sys.argv[1], "--no-setup", "--iie", "--disk", str(disk)]
            # Both must finish a sector-zero timing measurement (RTS at $8B74).
            subprocess.run(boot + ["--cycles", "20000000", "--until", "0x8B74"], check=True)
            # This revision on an enhanced IIe takes BRK at $007E after the
            # failed measurement. Check the actual branch outcome in both boots.
            failure = subprocess.run(boot + ["--cycles", "45000000", "--until", "0x007e"])
            if failure.returncode != (4 if index == 0 else 0):
                raise RuntimeError(f"unexpected BRK path on {disk.name}: {failure.returncode}")
            frame = Path(work) / "screen.ppm"
            screen = subprocess.check_output(boot + ["--type", "30: ", "--cycles", "45000000",
                                             "--screen-text", "--screenshot", str(frame)], text=True)
            compact = "".join(screen.split())
            menu = "S)TARTGAMEU)TILITIEST)ITLEPAGE" in compact
            if index == 0:
                if not menu or "VERSION2.1OF22-JAN-82" not in compact:
                    raise RuntimeError(f"measured layout missed the game menu: {screen}")
            elif menu or hashlib.sha256(frame.read_bytes()).hexdigest() != (
                    "df7619a43e4eb7adedd347d980b401ced8fd0adf16f3479b0119dcf5ae89ee5f"):
                raise RuntimeError(f"control missed the expected failure screen: {screen}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
