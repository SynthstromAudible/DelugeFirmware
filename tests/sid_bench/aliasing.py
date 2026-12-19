#!/usr/bin/env python3
# The SID benchmark's saws' aliasing (plus noise) as the energy in FFT bins away from every harmonic of the note, relative to the harmonics' energy.
# Blackman-Harris window (sidelobes about -92 dB), 32768 samples from the end of each render. Plain Python, no numpy.
# Usage: aliasing.py [the benchmark's wav directory]
import cmath
import math
import struct
import sys
import wave

PAL = 985248.0
SR = 44100
N = 32768
CPS = round(PAL / SR * 65536)


def read(path):
    with wave.open(path) as w:
        n = w.getnframes()
        return list(struct.unpack(f"<{n}h", w.readframes(n)))


def fft(a):
    n = len(a)
    j = 0
    for i in range(1, n):
        bit = n >> 1
        while j & bit:
            j ^= bit
            bit >>= 1
        j |= bit
        if i < j:
            a[i], a[j] = a[j], a[i]
    size = 2
    while size <= n:
        w = cmath.exp(-2j * math.pi / size)
        half = size // 2
        tw = [w**k for k in range(half)]
        for start in range(0, n, size):
            for k in range(half):
                u = a[start + k]
                v = a[start + k + half] * tw[k]
                a[start + k] = u + v
                a[start + k + half] = u - v
        size <<= 1
    return a


def window(i):
    t = 2 * math.pi * i / (N - 1)
    return (
        0.35875
        - 0.48829 * math.cos(t)
        + 0.14128 * math.cos(2 * t)
        - 0.01168 * math.cos(3 * t)
    )


def alias_db(x, f):
    x = x[-N:]
    spec = fft([complex(v * window(i)) for i, v in enumerate(x)])
    power = [abs(c) ** 2 for c in spec[: N // 2]]
    harmonic = [False] * (N // 2)
    spacing = f * N
    k = 0
    while k * spacing < N // 2 + 8:
        centre = k * spacing
        for b in range(max(0, int(centre) - 6), min(N // 2, int(centre) + 8)):
            harmonic[b] = True
        k += 1
    h = sum(p for p, m in zip(power, harmonic) if m and p)
    r = sum(p for p, m in zip(power, harmonic) if not m)
    return 10 * math.log10(max(r, 1e-30) / h)


def f_va(hz):
    return int(hz / SR * 2**32) / 2**32


def f_sid(hz):
    reg = min(65535, int(hz * 2**24 / PAL + 0.5))
    return reg / 2**24 * CPS / 65536


directory = sys.argv[1] if len(sys.argv) > 1 else "."
for name, kind in [
    ("va_saw", "va"),
    ("parts_voice", "sid"),
    ("chip_fast_1v", "sid"),
    ("chip_resamp_int_1v", "sid"),
]:
    for hz in (110, 1760):
        f = f_va(hz) if kind == "va" else f_sid(hz)
        db = alias_db(read(f"{directory}/{name}_{hz}hz.wav"), f)
        print(f"{name:<22} {hz:5d} Hz  aliasing {db:6.1f} dB", flush=True)
