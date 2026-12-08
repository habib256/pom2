"""Boot the player in POM2 and exercise keyboard, timing and card boundaries."""
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

from rebuild import HERE, IMAGE

EMU = HERE.parents[1] / "build/pom2_headless"
ENTER = r"\r"
ESC = chr(27)


def fixture(image):
    # A six-second constant chord with a distinctive final frame. Its R13
    # stream requests no retrigger, including on entry from a previous song.
    frames = 300
    columns = [bytes([v]) * frames for v in (80, 0, 100, 0, 120, 0, 0, 56, 13, 14, 15, 2, 0, 255)]
    columns[0] = columns[0][:-1] + bytes([81])
    data = bytearray(30)
    struct.pack_into("<H", data, 0, frames)
    for reg, column in enumerate(columns):
        struct.pack_into("<H", data, 2 + 2 * reg, len(data))
        for at in range(0, frames, 128):
            chunk = column[at:at + 128]
            data.append(len(chunk) - 1)
            data.extend(chunk)
    packed = zlib.compress(data)[2:-4]
    assert len(packed) <= 256
    image[3*4096:3*4096 + len(packed)] = packed


def capture(path):
    data = path.read_bytes()
    pos = 0x34 + struct.unpack_from("<I", data, 0x34)[0]
    sample = 0
    events = []
    while data[pos] != 0x66:
        command = data[pos]
        pos += 1
        if command == 0xa0:
            reg, value = data[pos:pos + 2]
            events.append((sample, reg, value))
            pos += 2
        elif command == 0x61:
            sample += struct.unpack_from("<H", data, pos)[0]
            pos += 2
        elif command in (0x62, 0x63):
            sample += 735 if command == 0x62 else 882
        elif 0x70 <= command <= 0x7f:
            sample += command - 0x6f
        else:
            raise ValueError(f"Unexpected VGM command {command:#x}")
    return events


def boot(disk, keys, seconds, *, card=True):
    args = [EMU, "--iie", "--disk", disk, "--no-setup", "--screen-text",
            "--frames", str(60 * seconds)]
    trace = disk.with_suffix(".vgm")
    if card:
        args += ["--mockingboard", "4", "--vgm", trace]
    for when, key in keys:
        args += ["--type", f"{when}:{key}"]
    screen = subprocess.run(args, capture_output=True, text=True, timeout=60, check=True).stdout
    return screen, capture(trace) if card else []


def main():
    checks = {}
    with tempfile.TemporaryDirectory() as temp:
        disk = Path(temp) / "jukebox.dsk"
        image = bytearray(IMAGE.read_bytes())
        fixture(image)
        disk.write_bytes(image)
        for key, title in (("j", "02 - ENCHANTED"), ("k", "40 - BANKOK")):
            screen, _ = boot(disk, [(5, key), (6, ENTER)], 17)
            checks[f"lowercase {key}"] = title in screen and "> LECTURE" in screen
        screen, _ = boot(disk, [(5, ENTER)], 10, card=False)
        checks["missing card diagnosis"] = "MOCKINGBOARD ABSENTE" in screen
        screen, _ = boot(disk, [(5, ENTER), (9, ESC)], 11, card=False)
        checks["return from missing card"] = "CHOISISSEZ" in screen
        screen, events = boot(disk, [(5, ENTER), (9, " ")], 12)
        checks["pause silences three meters"] = "= PAUSE" in screen and all(
            f"{ch}  ................" in screen for ch in "ABC")
        screen, events = boot(disk, [(5, ENTER), (9, " "), (12, " ")], 13)
        checks["resume restores the chord"] = "> LECTURE" in screen and [
            v for _, reg, v in events if reg == 10][-1:] == [15]
        screen, events = boot(disk, [(5, ENTER)], 18)
        last = next(s for s, reg, v in events if reg == 0 and v == 81)
        mute = next(s for s, reg, v in events if s > last and reg == 10 and v == 0)
        checks["full final frame"] = 870 <= mute - last <= 900
        checks["automatic return at end"] = "CHOISISSEZ" in screen
        screen, events = boot(disk, [(5, "K"), (6, ENTER), (7, ESC)], 8)
        checks["cancel long seek"] = "CHOISISSEZ" in screen and not any(
            reg == 0 and value for _, reg, value in events)
        # The next selection must still load after an interrupted backward/forward seek.
        screen, _ = boot(disk, [(5, "K"), (6, ENTER), (7, ESC), (11, "J"), (12, ENTER)], 17)
        checks["play after interrupted seek"] = "01 - GOLDRUNNER" in screen and "> LECTURE" in screen
    for name, passed in checks.items():
        print(f"{'PASS' if passed else 'FAIL'}  {name}")
    return not all(checks.values())


if __name__ == "__main__":
    raise SystemExit(main())
