#!/usr/bin/env python3
"""The luminance kernel of the composite decoder (lumaK), and its response.

Seventeen symmetric taps at 14.31818 MHz, printed centre first. Least squares:
flat to 2.4 MHz, nothing above 4.2 MHz, under four exact conditions: gain 1 at
0 Hz, 0.5 (-6 dB) at 3.0 MHz, 0 at fs/4 (the colour subcarrier) and at fs/2.
Sources and grades: src/NtscPostProcessor.cpp. No dependency.
"""
import math

FS, TAPS, N = 14.31818, 9, 1500


def row(f):
    return [1.0] + [2 * math.cos(2 * math.pi * f / FS * i) for i in range(1, TAPS)]


def solve(m, v):
    n = len(v)
    m = [r + [x] for r, x in zip(m, v)]
    for c in range(n):
        p = max(range(c, n), key=lambda r: abs(m[r][c]))
        m[c], m[p] = m[p], m[c]
        for r in range(n):
            if r != c:
                q = m[r][c] / m[c][c]
                m[r] = [a - q * b for a, b in zip(m[r], m[c])]
    return [m[i][n] / m[i][i] for i in range(n)]


def kernel():
    fixed = ((0.0, 1.0), (3.0, 0.5), (FS / 4, 0.0), (FS / 2, 0.0))
    size = TAPS + len(fixed)
    a, b = [[0.0] * size for _ in range(size)], [0.0] * size
    for n in range(N):
        f = n * FS / 2 / (N - 1)
        if 2.4 <= f <= 4.2:
            continue
        r = row(f)
        for i in range(TAPS):
            b[i] += r[i] if f < 2.4 else 0.0
            for j in range(TAPS):
                a[i][j] += r[i] * r[j]
    for c, (f, gain) in enumerate(fixed):
        b[TAPS + c] = gain
        for i, x in enumerate(row(f)):
            a[i][TAPS + c] = a[TAPS + c][i] = x
    return solve(a, b)[:TAPS]


if __name__ == "__main__":
    k = kernel()
    print(", ".join(f"{x:.5f}" for x in k))
    for f in (0, 1, 2, 2.5, 3, FS / 4, 4, 5, FS / 2):
        print(f"  {f:6.3f} MHz  {sum(x * y for x, y in zip(k, row(f))):+.3f}")
