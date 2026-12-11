"""Compare phrase duration, spectral balance and vowel pitch at two RATE settings with Tom Charlesworth's SSI263 recordings."""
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


def active_span(levels):
    # First and last 10 ms windows within 20 dB of this phrase's peak.
    threshold = max(levels) * 0.1
    active = [i for i, level in enumerate(levels) if level > threshold]
    if not active:
        raise ValueError("silent phrase")
    return active[0], active[-1] + 1


def levels_for(path, input_options=(), audio_filter="highpass=f=80:p=2"):
    # Analyse both sources through the same two-pole 80 Hz high-pass. The
    # published capture includes large slow baseline shifts at phoneme edges.
    raw = subprocess.check_output(["ffmpeg", "-v", "error", *input_options, "-i", path,
                                   "-af", audio_filter, "-f", "s16le",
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
    spans = []
    for start, end in zip(edges, edges[1:]):
        first, stop = active_span(levels[start:end])
        spans.append((start + first, start + stop))
    return spans


def band_levels(path, options=()):
    return [levels_for(path, options, f"highpass=f={lo}:p=2,lowpass=f={hi}:p=2")
            for lo, hi in [(300, 2000), (2000, 8000)]]


def band_balance(bands, span, thirds):
    first, stop = span
    third = (stop - first) // 3
    sections = (slice(first, first + third), slice(stop - third, stop)) if thirds else (slice(first, stop),)
    balances = []
    for section in sections:
        powers = [sum(x*x for x in band[section]) for band in bands]
        if min(powers) <= 0:
            raise ValueError("silent analysis band")
        balances.append(10 * math.log10(powers[1] / powers[0]))
    return balances


def verify_balance(rate, key, reference, emulated):
    for region, expected, actual in zip(("opening", "closing") if key == "B" else ("whole",), reference, emulated):
        print(f"RATE {rate}, {key} {region}: hardware {expected:.1f} dB, POM2 {actual:.1f} dB")
        if abs(actual - expected) > 3:
            raise ValueError(f"{key} {region} at RATE {rate}: band balance differs by more than 3 dB")


def opening_pitch(path, options, onset):
    # First voiced vowel of "Ouch!". Take 40 ms starting 15 ms into its span.
    raw = subprocess.check_output(["ffmpeg", "-v", "error", *options, "-i", path,
                                   "-af", "highpass=f=150,lowpass=f=1500", "-ac", "1",
                                   "-ar", "8000", "-f", "s16le", "-"])
    samples = array.array("h", raw)
    if sys.byteorder == "big":
        samples.byteswap()
    start = onset * 80 + 120
    window = samples[start:start + 320]
    if len(window) != 320:
        raise ValueError("incomplete Ouch vowel")
    # Normalized autocorrelation, searching periods from 4.5 to 20 ms.
    correlations = []
    for lag in range(36, 161):
        a, b = window[:-lag], window[lag:]
        norm = math.sqrt(sum(x*x for x in a) * sum(y*y for y in b))
        correlations.append((sum(x*y for x, y in zip(a, b)) / norm if norm else 0, lag))
    peak, period = max(correlations)
    if peak < 0.7 or period in (36, 160):
        raise ValueError(f"Ouch vowel has ambiguous period: peak {peak:.3f}, lag {period}")
    return 8000 / period


def main():
    root = Path(sys.argv[2])
    for name, digest in FILES.items():
        if hashlib.sha256((root / name).read_bytes()).hexdigest() != digest:
            raise ValueError(f"unexpected contents of {name}")
    native_rom = sys.argv[3:]
    with tempfile.TemporaryDirectory() as work:
        capture = Path(work) / "phrase.f32"
        mode = "speech-native" if native_rom else "speech"
        with Guest(sys.argv[1], mode, root / "play-sc01-using-ssi263.dsk", capture, *native_rom) as guest:
            compare(guest, root, capture, bool(native_rom))
    return 0


def compare(guest, root, capture, native):
    guest.run(14000000)
    guest.wait_for("Slot #4:SSI263")
    spans = {}
    pcm = "f32le" if sys.byteorder == "little" else "f32be"
    for rate in "BC":
        guest.type("R")
        guest.wait_for("R=$" + rate)
        options = ("-f", pcm, "-ar", "44100", "-ac", "1")
        recording = root / f"ssi-{rate}.mp4"
        ref_bands = None if native else band_levels(recording)
        reference = measured(recording)
        for key, ref_span in zip("ABCDEFG", reference):
            if native and key != "B":
                continue
            expected = ref_span[1] - ref_span[0]
            if guest.command(f"phrase {ord(key)}") != "OK" or capture.stat().st_size != 44100 * 5 * 4:
                raise ValueError(f"{key}: incomplete guest capture")
            levels = levels_for(capture, options)
            if len(levels) != 500 or not all(math.isfinite(x) for x in levels):
                raise ValueError(f"{key}: incomplete audio capture")
            span = active_span(levels)
            observed = span[1] - span[0]
            if key == "B":
                pitch = opening_pitch(capture, options, span[0])
                ref_pitch = opening_pitch(recording, (), ref_span[0])
                print(f"RATE {rate}, vowel pitch: hardware {ref_pitch:.1f} Hz, POM2 {pitch:.1f} Hz")
                if native and abs(pitch - ref_pitch) > 2:
                    raise ValueError(f"native Ouch pitch differs by more than 2 Hz at RATE {rate}")
            if native:
                continue
            hardware = band_balance(ref_bands, ref_span, key == "B")
            emulated = band_balance(band_levels(capture, options), span, key == "B")
            verify_balance(rate, key, hardware, emulated)
            spans[rate, key] = (expected, observed)
            print(f"RATE {rate}, {key}: recording {expected*10} ms, POM2 {observed*10} ms")
            # Current largest discrepancy is five windows. One extra window
            # allows an endpoint to cross a bin boundary between decoder builds.
            if abs(observed - expected) > 6:
                raise ValueError(f"{key} at RATE {rate}: absolute duration differs by more than 60 ms")
    if native:
        return
    # Also compare the rate effect per phrase.
    # Allow 5 percentage points for threshold crossings in these 10 ms windows.
    for key in "ABCDEFG":
        b_ref, b_emu = spans["B", key]
        c_ref, c_emu = spans["C", key]
        if not (c_ref < b_ref and c_emu < b_emu) or abs(c_ref/b_ref - c_emu/b_emu) > 0.05:
            raise ValueError(f"{key}: C/B duration ratio {c_emu/b_emu:.3f}, hardware {c_ref/b_ref:.3f}")


if __name__ == "__main__":
    sys.exit(main())
