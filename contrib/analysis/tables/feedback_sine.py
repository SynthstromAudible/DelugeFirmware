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
"""Fits the sine oscillator's two tables, kFeedback and kColourLevel in src/dsp/fixed/osc/analog/cores/sine.h.

A sine fed back into itself with no delay, y = sin(theta + beta y), is read by the firmware as a polynomial in v, the
phase from halfway through the cycle as a signed half cycle, with z = v^2:

    y = v (1 - z) (c0 + c1 z + c2 z^2 + c3 z^4 + c4 z^8)

Each c is a cubic in the feedback beta. This fits all of them to the exact wave, prints them as kFeedback has them, and
then how close they come. The plain sine (row 0) is fitted first, for the least worst error in the wave. The other rows
are then fitted together, over the whole range of feedback, for the least worst error in the harmonics' levels.

Colour c moves the sine y to (1 - c) y + c y^3, which is quieter. What brings it back to the plain sine's RMS is
(1 - c/2 + c^2/8)^-0.5 with no feedback. kColourLevel is k in 1 + k0 c + k1 c^2 + k2 c^3, which is fitted to that for
the least worst error in dB, and exact at 0.

It needs numpy: uv run --with numpy contrib/analysis/tables/feedback_sine.py
"""

import numpy as np

POWERS = (
    0,
    1,
    2,
    4,
    8,
)  # of z, one a coefficient. Has to match fed_back_sine() in sine.h
DEGREE = 3  # of each coefficient in the feedback
PADDING = 3  # zeros after each row, which is loaded as two vectors

FEEDBACKS = np.arange(1, 41) / 40  # the settings fitted at
STEEPEST = 0.995  # the most feedback the exact wave is worked out at: at 1 its zero crossing is vertical
HARMONICS = 12  # how many are fitted
FLOOR_DB = (
    -40
)  # below the fundamental: harmonics under this count as if they were at it
WAVE_WEIGHT = 0.5  # the wave's own error, against 1 for a harmonic 1 dB out: keeps what's above those 12 in check
WAVE_STRIDE = 16  # the wave's error is taken at every 16th point

# Half a cycle: the other half is the same upside down
POINTS = 2048
CYCLES = (np.arange(POINTS) + 0.5) / POINTS / 2
THETA = 2 * np.pi * CYCLES
V = 1 - 2 * CYCLES
Z = V * V
BASIS = np.stack([V * (1 - Z) * Z**power for power in POWERS], axis=1)


def exact(beta):
    """The wave itself. With u = theta + beta y it's Kepler's equation, u - beta sin(u) = theta, solved by bisection."""
    low, high = THETA.copy(), np.minimum(THETA + beta, np.pi)
    for _ in range(60):
        middle = (low + high) / 2
        under = middle - beta * np.sin(middle) < THETA
        low, high = np.where(under, middle, low), np.where(under, high, middle)
    return np.sin((low + high) / 2)


def analysis(count):
    """What a half cycle is multiplied by for its first harmonics. The wave's odd, so they're all sines."""
    return np.sin(np.outer(np.arange(1, count + 1), THETA)) * 2 / POINTS


def solve(rows, target, weights):
    return np.linalg.lstsq(rows * weights[:, None], target * weights, rcond=None)[0]


def fit_plain_sine():
    """Row 0. Least squares over and over, each time weighing the points more where the error was large, which comes to
    the least worst error."""
    target = exact(0)
    weights = np.ones(POINTS)
    for _ in range(200):
        row = solve(BASIS, target, weights)
        error = np.abs(BASIS @ row - target)
        weights *= np.sqrt(error / error.max() + 0.02)
        weights /= weights.max()
    return row


def fit_feedback(plain):
    """The other rows, given row 0: one set of equations for every setting's harmonics and wave, solved as above but
    weighing only the harmonics again each time."""
    to_harmonics = analysis(HARMONICS)
    basis_harmonics = to_harmonics @ BASIS
    rows, target, is_harmonic = [], [], []

    def add(basis, wanted, scale, powers, harmonic):
        for_each_power = np.einsum("nk,j->njk", basis * scale[:, None], powers)
        rows.append(for_each_power.reshape(len(wanted), -1))
        target.append((wanted - basis @ plain) * scale)
        is_harmonic.append(np.full(len(wanted), harmonic))

    for beta in FEEDBACKS:
        powers = beta ** np.arange(1, DEGREE + 1)
        wave = exact(min(beta, STEEPEST))
        harmonics = to_harmonics @ wave
        level = np.abs(harmonics)
        # An error of 1 is then about 1 dB: 20 log10(1 + x) is about 8.7 x
        per_db = 8.7 / np.maximum(level, level[0] * 10 ** (FLOOR_DB / 20))
        add(basis_harmonics, harmonics, per_db, powers, True)
        points = slice(None, None, WAVE_STRIDE)
        some = wave[points]
        add(BASIS[points], some, np.full(len(some), WAVE_WEIGHT), powers, False)

    rows, target = np.concatenate(rows), np.concatenate(target)
    is_harmonic = np.concatenate(is_harmonic)
    weights = np.ones(len(target))
    for _ in range(120):
        solution = solve(rows, target, weights)
        error = np.abs(rows @ solution - target)[is_harmonic]
        weights[is_harmonic] *= np.sqrt(error / error.max() + 0.05)
        weights[is_harmonic] /= weights[is_harmonic].max()
    return solution.reshape(DEGREE, len(POWERS))


def colour_level(colour):
    return (1 - colour / 2 + colour**2 / 8) ** -0.5


def fit_colour_level():
    """By exchange (Remez): the least worst error reaches the same size, by turns above and below, at one more colour
    than there are coefficients. So solve for that at some four, move them to where the error's largest, and repeat."""
    colours = np.arange(1, 10001) / 10000
    level = colour_level(colours)
    basis = (
        colours[:, None] ** [1, 2, 3] / level[:, None]
    )  # errors relative to the level
    target = (level - 1) / level
    turns = np.array([1000, 5000, 9000, 9999])
    while True:
        alternating = np.column_stack([basis[turns], [1, -1, 1, -1]])
        *row, _ = np.linalg.solve(alternating, target[turns])
        error = target - basis @ row
        crossings = np.flatnonzero(np.diff(np.sign(error))) + 1
        stretches = np.split(np.arange(len(colours)), crossings)
        largest = np.array([s[np.abs(error[s]).argmax()] for s in stretches])
        if np.array_equal(largest, turns):
            return np.array(row)
        turns = largest


def decibels(harmonics):
    """Below the fundamental"""
    return 20 * np.log10(np.abs(harmonics / harmonics[0]) + 1e-9)


def report(table, level):
    """How close the coefficients come, as floats."""
    error = np.abs(BASIS @ table[0] - exact(0)).max()
    print(f"\nPlain sine: within {error:.1e} ({20 * np.log10(error):.0f} dB)")

    to_harmonics = analysis(24)
    worst = 0
    for beta in np.arange(101) / 100:
        wanted = decibels(to_harmonics @ exact(min(beta, STEEPEST)))
        wave = BASIS @ (beta ** np.arange(DEGREE + 1) @ table)
        got = decibels(to_harmonics @ wave)
        counted = wanted[:8] > FLOOR_DB
        worst = max(worst, np.abs(got - wanted)[:8][counted].max())
    print(f"First 8 harmonics, where above {FLOOR_DB} dB: within {worst:.2f} dB")
    for harmonic in (16, 24):
        difference = (got - wanted)[harmonic - 1]
        print(f"Harmonic {harmonic} at full feedback: {difference:+.1f} dB")

    colours = np.arange(1001) / 1000
    ratio = (1 + colours[:, None] ** [1, 2, 3] @ level) / colour_level(colours)
    print(f"Colour's level: within {20 * np.log10(np.abs(ratio - 1).max() + 1):.4f} dB")


def main():
    plain = fit_plain_sine()
    table = np.vstack([plain, fit_feedback(plain)]).astype(np.float32)
    level = fit_colour_level().astype(np.float32)
    print("kFeedback:")
    for row in table:
        values = [f"{value:.9g}f" for value in row] + ["0.f"] * PADDING
        print("    {" + ", ".join(values) + "},")
    print("kColourLevel:")
    print("    {" + ", ".join(f"{value:.9g}f" for value in level) + "}")
    report(table.astype(float), level.astype(float))


if __name__ == "__main__":
    main()
