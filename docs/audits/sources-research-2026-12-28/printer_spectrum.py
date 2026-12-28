#!/usr/bin/env python3
"""Measure the bundled ImageWriter II loops. Requires Python 3 and FFmpeg."""
from array import array
from cmath import exp
from math import cos, pi
from pathlib import Path
import subprocess
import sys

SAMPLES = Path(__file__).resolve().parents[3] / "roms" / "printer_samples"
RATE = 44100


def decode(path):
    raw = subprocess.check_output([
        "ffmpeg", "-v", "error", "-i", str(path), "-ac", "1",
        "-ar", str(RATE), "-f", "f32le", "-"
    ])
    mono = array("f", raw)
    if sys.byteorder == "big":
        mono.byteswap()
    return mono


def spectrum(samples, n):
    """Sum one-sided power over complete 50%-overlapped periodic Hann windows."""
    if len(samples) < n or n < 4 or n & (n - 1):
        raise ValueError("need a complete power-of-two window")
    window = [0.5 - 0.5 * cos(2 * pi * i / n) for i in range(n)]
    # Iterative radix-2 FFT. Precompute the permutation and twiddle factors.
    bits = n.bit_length() - 1
    order = [int(f"{i:0{bits}b}"[::-1], 2) for i in range(n)]
    roots = [exp(-2j * pi * i / n) for i in range(n // 2)]
    power = [0.] * (n // 2 + 1)
    for start in range(0, len(samples) - n + 1, n // 2):
        frame = samples[start:start + n]
        mean = sum(frame) / n
        x = [(frame[i] - mean) * window[i] for i in order]
        energy = sum(a * a for a in x)
        width = 2
        while width <= n:
            half = width // 2
            for base in range(0, n, width):
                for i in range(half):
                    j = base + i
                    a, b = x[j], roots[i * (n // width)] * x[j + half]
                    x[j], x[j + half] = a + b, a - b
            width *= 2
        bins = [abs(a) ** 2 for a in x[:n // 2 + 1]]
        bins[0] *= 0.5
        bins[-1] *= 0.5
        if abs(2 * sum(bins) / n - energy) > 1e-9 * max(1, energy):
            raise ArithmeticError("FFT failed energy conservation")
        for i, value in enumerate(bins):
            power[i] += value
    return power


def summarize(samples, n):
    power = spectrum(samples, n)
    total = sum(power)
    hz = RATE / n
    peak = max(range(len(power)), key=power.__getitem__)
    in_band = sum(v for i, v in enumerate(power) if 900 <= i * hz < 1000)
    above = sum(v for i, v in enumerate(power) if i * hz >= 5000)
    cumulative = 0.
    for i, value in enumerate(power):
        cumulative += value
        if cumulative >= 0.9 * total:
            return peak * hz, 100 * in_band / total, 100 * above / total, i * hz


if __name__ == "__main__":
    print("loop      window   peak_Hz  900-1000_%  >=5000_%   p90_Hz")
    for mode in ("draft", "medium", "nlq"):
        samples = decode(SAMPLES / f"print_{mode}_loop.mp3")
        for n in (2048, 4096, 8192):
            peak, band, above, p90 = summarize(samples, n)
            print(f"{mode:9} {n:6} {peak:9.1f} {band:11.2f} {above:9.2f} {p90:8.1f}")
