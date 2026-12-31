#!/usr/bin/env python3
# Copyright © 2026 Mark Adams
#
# This file is part of The Synthstrom Audible Deluge Firmware.
#
# The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
# terms of the GNU General Public License as published by the Free Software Foundation,
# either version 3 of the License, or (at your option) any later version.
#
# This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
# without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
# See the GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License along with this program.
# If not, see <https://www.gnu.org/licenses/>.
"""Picks the two pitched exciter waveforms, kWaveforms in src/dsp/fixed/osc/pitched.h.

Each waveform is 32 random values that a note reads as 256 entries. So the values come round again within a period,
and most random picks leave some harmonics far louder than the rest, or an echo: the period is like itself some way
along, which sounds like a comb filter. So this makes a lot of them, scores how even their harmonics are and how
strong their echoes, and prints the best two that aren't alike.

It needs numpy: uv run --with numpy contrib/analysis/tables/pitched_waveforms.py
"""

import numpy as np

CANDIDATES = 60000
SHORTLIST = 12  # how many of the best the two are picked from
MOST_ALIKE = 0.1  # the most the two may correlate
LEVEL_DB = -8.8  # every waveform's RMS, against a full scale of 128

# Has to match waveform_index() in pitched.h
ENTRIES = np.arange(256)
INDEX = ((ENTRIES + 2 * ENTRIES * ENTRIES) & 255) >> 3


def lowbias32(x):
    """Chris Wellons' hash, as in pitched.h."""
    x = x.astype(np.uint32)
    x ^= x >> np.uint32(16)
    x *= np.uint32(0x7FEB352D)
    x ^= x >> np.uint32(15)
    x *= np.uint32(0x846CA68B)
    x ^= x >> np.uint32(16)
    return x


def make_waveforms(count):
    """One waveform a row, in 128ths. Every 4 values 8 apart add up to 0, so no step count has a DC offset."""
    hashed = lowbias32(np.arange(count * 32) + 1).astype(np.int32) / 2**31
    values = hashed.reshape(count, 4, 8)
    values -= values.mean(axis=1, keepdims=True)
    rms = np.sqrt((values**2).mean(axis=(1, 2), keepdims=True))
    values = np.rint(values * 128 * 10 ** (LEVEL_DB / 20) / rms)
    values[:, 3] = -values[:, :3].sum(
        axis=1
    )  # takes up the rounding, so they add up exactly
    return values.reshape(count, 32)


def unevenness(steps):
    """How far each row's loudest harmonic is above the mean in dB, and what share are 15 dB or more below it."""
    count = steps.shape[-1]
    harmonics = np.arange(1, count // 2)
    power = np.abs(np.fft.rfft(steps))[:, 1 : count // 2] ** 2
    power = power[
        :, harmonics % 4 != 0
    ]  # every 4th is always 0, as every 4 entries 64 apart add up to 0
    power /= power.mean(axis=1, keepdims=True)
    return 10 * np.log10(power.max(axis=1)), (power < 10**-1.5).mean(axis=1)


def strongest_echo(steps):
    """How like itself each row is, from 0 to 1, at the distance along the period where it's most so."""
    count = steps.shape[-1]
    likeness = np.fft.irfft(np.abs(np.fft.rfft(steps)) ** 2, count)
    likeness /= likeness[:, :1]
    distance = np.arange(count)
    # Entries a quarter period apart are always somewhat alike, as each 4 add up to 0
    counted = (distance > 0) & (distance <= count // 2) & (distance % (count // 4) != 0)
    return np.abs(likeness[:, counted]).max(axis=1)


def weakest_fundamental(entries):
    """How far the fundamental is below the whole level of 4 steps, in dB, on the note where it's weakest."""
    steps = entries.reshape(-1, 4, 64)
    fundamental = 2 * np.abs(np.fft.fft(steps, axis=1)[:, 1]) ** 2 / 4
    level = (steps**2).sum(axis=1).mean(axis=1, keepdims=True)
    return -10 * np.log10((fundamental / level).min(axis=1) + 1e-9)


def worst(measure, entries, stride):
    """A measure of every stride-th entry, the worst over all the offsets a note can start from."""
    return np.max(
        [measure(entries[:, offset::stride]) for offset in range(stride)], axis=0
    )


def main():
    waveforms = make_waveforms(CANDIDATES)
    entries = waveforms[:, INDEX].astype(np.float32)
    # A lower score is better. 0.1 of echo counts as much as 3 dB on the loudest harmonic, or 10% more quiet ones. The
    # 256 steps count most: they're the hardest for 32 values to do well
    score = np.zeros(CANDIDATES)
    for stride, weight in ((1, 1), (2, 0.5), (4, 0.5), (8, 0.25)):
        peak, quiet = worst(unevenness, entries, stride)
        echo = worst(strongest_echo, entries, stride)
        score += weight * (peak + 30 * quiet + 30 * echo)
    # At few steps there's no room for echoes, but a note's fundamental can come out weak
    for stride in (16, 32):
        _, quiet = worst(unevenness, entries, stride)
        score += 5 * quiet
    score += 0.5 * weakest_fundamental(entries)
    score[np.abs(waveforms).max(axis=1) > 127] = np.inf  # doesn't fit in 8 bits

    best = score.argsort()[:SHORTLIST]
    alike = np.abs(np.corrcoef(entries[best]))
    pairs = [
        (score[best[a]] + score[best[b]], best[a], best[b])
        for a in range(SHORTLIST)
        for b in range(a)
        if alike[a, b] <= MOST_ALIKE
    ]
    _, *chosen = min(pairs)

    for number in chosen:
        print(f"// candidate {number}")
        for row in waveforms[number].astype(int).reshape(4, 8):
            print(", ".join(f"{value:4d}" for value in row) + ",")


if __name__ == "__main__":
    main()
