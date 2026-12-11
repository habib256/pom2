"""Compare phrase duration at two RATE settings with Tom Charlesworth's SSI263 recordings."""
import array
import hashlib
import math
from pathlib import Path
import subprocess
import sys
import tempfile

from card_scenarios import Guest

# play-sc01-using-ssi263 README, audio-only MP4s, seven phrases A..G in order.
FILES = {
    "play-sc01-using-ssi263.dsk": "c087dbf8854137b05919a7046fce55f736d26ed7a94cfd2d6dd79f2ab2d6bcc3",
    "ssi-B.mp4": "a33bb30d740c5a3e0e10036115dc433b69a22fd0a5122172417373739ef3ccae",
    "ssi-C.mp4": "296a453e03d48805265f757ad0b879cecd904eadf98eacfc148c3e5b00d78b61",
}


def duration(levels):
    # First and last 10 ms windows within 20 dB of this phrase's peak.
    threshold = max(levels) * 0.1
    active = [i for i, level in enumerate(levels) if level > threshold]
    if not active:
        raise ValueError("silent phrase")
    return active[-1] - active[0] + 1


def levels_for(path, input_options=()):
    # Analyse both sources through the same two-pole 80 Hz high-pass. The
    # published capture includes large slow baseline shifts at phoneme edges.
    raw = subprocess.check_output(["ffmpeg", "-v", "error", *input_options, "-i", path,
                                   "-af", "highpass=f=80:p=2", "-f", "s16le",
                                   "-ac", "1", "-ar", "44100", "-"])
    samples = array.array("h", raw)
    if sys.byteorder == "big":
        samples.byteswap()
    return [math.sqrt(sum(v*v for v in samples[i:i+441]) / 441) / 32768
            for i in range(0, len(samples)-440, 441)]


def measured(path):
    levels = levels_for(path)
    # Separate the seven manual keypresses above the recording's noise floor.
    groups = []
    for i, level in enumerate(levels):
        if level <= 10 ** (-35/20):
            continue
        if not groups or i - groups[-1][-1] > 25:
            groups.append([])
        groups[-1].append(i)
    if len(groups) != 7:
        raise ValueError(f"{path}: found {len(groups)} phrases")
    # The floor locates keypresses only. Split in the quiet gaps so each
    # duration uses its own relative threshold for both endpoints.
    edges = [0] + [(a[-1] + b[0]) // 2 for a, b in zip(groups, groups[1:])] + [len(levels)]
    return [duration(levels[start:end]) for start, end in zip(edges, edges[1:])]


def main():
    root = Path(sys.argv[2])
    for name, digest in FILES.items():
        if hashlib.sha256((root / name).read_bytes()).hexdigest() != digest:
            raise ValueError(f"unexpected contents of {name}")
    with tempfile.TemporaryDirectory() as work:
        capture = Path(work) / "phrase.f32"
        with Guest(sys.argv[1], "speech", root / "play-sc01-using-ssi263.dsk", capture) as guest:
            compare(guest, root, capture)
    return 0


def compare(guest, root, capture):
    guest.run(14000000)
    guest.wait_for("Slot #4:SSI263")
    spans = {}
    pcm = "f32le" if sys.byteorder == "little" else "f32be"
    for rate in "BC":
        guest.type("R")
        guest.wait_for("R=$" + rate)
        reference = measured(root / f"ssi-{rate}.mp4")
        for key, expected in zip("ABCDEFG", reference):
            if guest.command(f"phrase {ord(key)}") != "OK" or capture.stat().st_size != 44100 * 5 * 4:
                raise ValueError(f"{key}: incomplete guest capture")
            levels = levels_for(capture, ("-f", pcm, "-ar", "44100", "-ac", "1"))
            if len(levels) != 500 or not all(math.isfinite(x) for x in levels):
                raise ValueError(f"{key}: incomplete audio capture")
            observed = duration(levels)
            spans[rate, key] = (expected, observed)
            print(f"RATE {rate}, {key}: recording {expected*10} ms, POM2 {observed*10} ms")
            # Current largest discrepancy is five windows. One extra window
            # allows an endpoint to cross a bin boundary between decoder builds.
            if abs(observed - expected) > 6:
                raise ValueError(f"{key} at RATE {rate}: absolute duration differs by more than 60 ms")
    # Also compare the rate effect per phrase.
    # Allow 5 percentage points for threshold crossings in these 10 ms windows.
    for key in "ABCDEFG":
        b_ref, b_emu = spans["B", key]
        c_ref, c_emu = spans["C", key]
        if not (c_ref < b_ref and c_emu < b_emu) or abs(c_ref/b_ref - c_emu/b_emu) > 0.05:
            raise ValueError(f"{key}: C/B duration ratio {c_emu/b_emu:.3f}, hardware {c_ref/b_ref:.3f}")


if __name__ == "__main__":
    sys.exit(main())
