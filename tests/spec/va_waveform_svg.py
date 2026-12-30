#!/usr/bin/env python3
"""Draws the complex synth mode's waveform plots for its documentation, from the engine itself.

The samples come from VaWaveformRender (va_waveform_render.cpp, built in the spec suite's build), which runs the
engine's own render_part(). This script says which settings to render, in the menus' units, converts them to the
engine's (as voice_virtual_analog.cpp does), and writes each figure as an SVG of panels, each three periods of the
pitch heard, all on the same axes and labelled with the swept controls' values only (each image's alt text on the
page says what they show). An oscillator's figure is a three by three grid of its two controls, each at its menu's
minimum, middle and maximum, and FM's and ring's a grid of the level against the ratio; the rest are a row of
three, one control swept. Standard library only.

Re-run it whenever the engine changes. From the repository root:

    cmake -S tests -B build/tests -G Ninja -DCMAKE_BUILD_TYPE=Debug   # once (see tests/ for the usual options)
    python3 tests/spec/va_waveform_svg.py

It builds VaWaveformRender in build/tests (--build to use another build directory), and writes the SVGs to
website/src/content/docs/features/assets/complex_synth/ (--out to write them somewhere else).
"""

import argparse
import html
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_OUT = ROOT / "website/src/content/docs/features/assets/complex_synth"

PERIOD = 256  # samples a cycle of the pitch heard
PERIODS = 3


# The menus' units into the engine's (voice_virtual_analog.cpp, paired_source_setup.h):
def bipolar(menu):
    """An oscillator's Timbre, or a square's Colour, -25 to +25: -1 to 1."""
    return menu / 25


def one_way(menu):
    """A sine's Colour, 0 to 50 (its menu goes one way): 0 to 1."""
    return menu / 50


def shape(menu):
    """A Shape, 0 to 50: 0 to 1."""
    return menu / 50


def level_final(menu):
    """A modulator's level (Mod colour), 0 to 50, as its param's final value, in the firmware's integer arithmetic (see
    va_glue_spec.cpp's level_final()): a volume param's square law, (menu / 25)^2 * 2^25, a little short at the top."""

    def times(a, b):
        return (a * b) >> 32

    preset = (
        2**31 - 1 if menu == 50 else -(2**31) if menu == 0 else menu * 85899345 - 2**31
    )
    positive = times(preset, 1 << 30) + (1 << 29)
    patched = times(1 << 29, positive) << 3
    return times((patched >> 16) * (patched >> 15), 1 << 25) << 5


def warper_colour(warp, menu):
    """A modulator's level as its warper's colour (paired_source_setup::warperLevelScale()): for FM that times 2
    cycles is the phase swing, 0 to 2 across the menu as in the FM mode; for ring it's the depth, 0 to 1, and for
    phase distortion the amount, 0 to 1."""
    if warp in ("ring", "phasedist"):
        return level_final(menu) / 134205440
    return level_final(menu) * 2.0**-26


class Panel:
    """One setting, labelled `label`: oscillator `model` with its menus `timbre`, `colour` and `shape`, under a
    warper of type `warp` with its `ratio`, `level` (Mod colour), `wshape` and `wtimbre`."""

    def __init__(
        self,
        label,
        model="saw",
        timbre=0,
        colour=0,
        shape=0,
        warp="off",
        ratio=1.0,
        level=0,
        wshape=0,
        wtimbre=0,
    ):
        self.label = label
        self.model = model
        self.timbre = timbre
        self.colour = colour
        self.shape = shape
        self.warp = warp
        self.ratio = ratio
        self.level = level
        self.wshape = wshape
        self.wtimbre = wtimbre

    def job(self, name):
        colour = one_way(self.colour) if self.model == "sine" else bipolar(self.colour)
        return " ".join(
            str(v)
            for v in (
                name,
                self.model,
                bipolar(self.timbre),
                colour,
                shape(self.shape),
                self.warp,
                self.ratio,
                warper_colour(self.warp, self.level),
                shape(self.wshape),
                bipolar(self.wtimbre),
            )
        )


def signed(value):
    return f"+{value}" if value > 0 else str(value)


# Each control's menu name, how its value's printed, and its minimum, middle and maximum in the menu (in this mode)
BIPOLAR = ((-25, 0, 25), signed)
ONE_WAY = ((0, 25, 50), str)
# The ratio's menu goes 0.01 to 32.00, but its ends show little (at 0.01 the modulator hardly moves in three cycles,
# at 32.00 it's too dense to read): an octave down, unison and an octave up instead
RATIO = ((0.5, 1.0, 2.0), lambda r: f"{r:.2f}")
# FM's level, likewise: at 0 it's the plain oscillator whatever the ratio, and above about 30 the wave folds too many
# times a cycle to read, so the grid sweeps the part of the menu where it's still clear what's going on
FM_LEVEL = ((10, 20, 30), str)
# Phase distortion's: 0 is the plain oscillator, and its ratio is the number of bends a cycle, so whole ones
PD_LEVEL = ((20, 35, 50), str)
PD_RATIO = ((1.0, 2.0, 3.0), RATIO[1])


def grid(model, across, down, **held):
    """A figure's panels: oscillator `model` with two controls (its own or its modulator's) swept against each other,
    in rows of COLUMNS. `across` and `down` are each (Panel's name for the control, its label, its values): `across`
    changes along each row, `down` from row to row, and everything else stays at `held` or its default."""
    (x, x_name, (x_settings, x_show)), (y, y_name, (y_settings, y_show)) = across, down
    assert len(x_settings) == COLUMNS
    return [
        Panel(
            f"{x_name} {x_show(xv)}, {y_name} {y_show(yv)}",
            model,
            **{**held, x: xv, y: yv},
        )
        for yv in y_settings
        for xv in x_settings
    ]


def warped(warp, control, name, values, model="saw", **held):
    """A figure's panels: a plain saw (or `model`) under a `warp` warper whose `control` is at each of `values`' settings, everything
    else at `held` or its default."""
    settings, show = values
    return [
        Panel(f"{name} {show(v)}", model, warp=warp, **{**held, control: v})
        for v in settings
    ]


# Layout, in px: panels in rows of COLUMNS, each PANEL_W by PANEL_H, its plot below its label
COLUMNS = 3
PANEL_W = 236
PANEL_H = 112
LABEL_H = 20
MARGIN = 12
GAP = 8

# Each figure: its file name, a description (the SVG's accessible name) and its panels. An oscillator's is a grid of
# its two controls, each at its minimum, middle and maximum; FM's and ring's is a grid of the level (FM's at 10, 20
# and 30) against the ratio (0.50, 1.00 and 2.00), on a plain saw. The rest are one control at its minimum, middle and maximum (a ratio at 0.50,
# 1.00 and 2.00), the others held at their defaults (ratio 1.00, level 0 and shape 0), but for the level where it would
# leave the swept control nothing to do. Each image's alt text on the page says what's held
FIGURES = [
    (
        "saw",
        "Saw oscillator at Timbre -25, 0 and +25 (across) and Shape 0, 25 and 50 (down)",
        grid("saw", ("timbre", "Timbre", BIPOLAR), ("shape", "Shape", ONE_WAY)),
    ),
    (
        "square",
        "Square oscillator at Timbre -25, 0 and +25 (across) and Colour -25, 0 and +25 (down)",
        grid("square", ("timbre", "Timbre", BIPOLAR), ("colour", "Colour", BIPOLAR)),
    ),
    (
        "sine",
        "Sine oscillator at Colour 0, 25 and 50 (across) and Shape 0, 25 and 50 (down)",
        grid("sine", ("colour", "Colour", ONE_WAY), ("shape", "Shape", ONE_WAY)),
    ),
    (
        "fm",
        "A saw under an FM modulator at level (Colour) 10, 20 and 30 (across) and Ratio 0.50, 1.00 and 2.00 (down)",
        grid(
            "saw", ("level", "Colour", FM_LEVEL), ("ratio", "Ratio", RATIO), warp="fm"
        ),
    ),
    (
        "fm-shape",
        "A saw under an FM modulator at Ratio 1.00 and level 20, at Shape 0, 25 and 50",
        warped("fm", "wshape", "Shape", ONE_WAY, level=20),
    ),
    (
        "sync-ratio",
        "A saw under a sync modulator at Ratio 0.50, 1.00 and 2.00",
        warped("sync", "ratio", "Ratio", RATIO),
    ),
    (
        "ring",
        "A saw under a ring modulator at level (Colour) 0, 25 and 50 (across) and Ratio 0.50, 1.00 and 2.00 (down)",
        grid(
            "saw", ("level", "Colour", ONE_WAY), ("ratio", "Ratio", RATIO), warp="ring"
        ),
    ),
    (
        "ring-shape",
        "A saw under a ring modulator at Ratio 1.00 and level 25, at Shape 0, 25 and 50",
        warped("ring", "wshape", "Shape", ONE_WAY, level=25),
    ),
    (
        "phase-distortion",
        "A sine under phase distortion at level (Colour) 20, 35 and 50 (across) and Ratio 1.00, 2.00 and 3.00 (down)",
        grid(
            "sine",
            ("level", "Colour", PD_LEVEL),
            ("ratio", "Ratio", PD_RATIO),
            warp="phasedist",
            wshape=20,
        ),
    ),
    (
        "phase-distortion-shape",
        "A saw under a phase distortion modulator at Ratio 3.00 and level 50, at Shape 0, 25 and 50",
        warped("phasedist", "wshape", "Shape", ONE_WAY, ratio=3.0, level=50),
    ),
    (
        "phase-distortion-timbre",
        "A sine under a phase distortion modulator at Ratio 2.00 and level 50, at Timbre -25, 0 and +25",
        warped(
            "phasedist", "wtimbre", "Timbre", BIPOLAR, model="sine", ratio=2.0, level=50
        ),
    ),
]

Y_RANGE = 2.0  # every plot shows -2 to +2, full scale being ±1

STYLE = (
    ":root{--bg:#fcfcfb;--ink:#0b0b0b;--rule:#d6d5cf;--zero:#a3a29b;--wave:#2a78d6}"
    "@media (prefers-color-scheme:dark){:root{--bg:#1a1a19;--ink:#f0efec;--rule:#3a3936;"
    "--zero:#6b6a64;--wave:#3987e5}}"
)
FONT = 'font-family="system-ui, -apple-system, Segoe UI, sans-serif"'


def simplify(points, tolerance):
    """Ramer-Douglas-Peucker: drops points within `tolerance` px of the line through their neighbours, so a ramp is
    two points and the file stays small, but every corner and jump stays where it is."""
    keep = [False] * len(points)
    keep[0] = keep[-1] = True
    stack = [(0, len(points) - 1)]
    while stack:
        first, last = stack.pop()
        (x0, y0), (x1, y1) = points[first], points[last]
        dx, dy = x1 - x0, y1 - y0
        length = (dx * dx + dy * dy) ** 0.5 or 1.0
        worst, worst_at = 0.0, None
        for i in range(first + 1, last):
            x, y = points[i]
            distance = abs(dy * (x - x0) - dx * (y - y0)) / length
            if distance > worst:
                worst, worst_at = distance, i
        if worst_at is not None and worst > tolerance:
            keep[worst_at] = True
            stack.append((first, worst_at))
            stack.append((worst_at, last))
    return [p for p, k in zip(points, keep) if k]


def panel_svg(x, y, label, samples):
    plot_x = x
    plot_y = y + LABEL_H
    plot_w = PANEL_W
    plot_h = PANEL_H - LABEL_H

    def to_y(value):
        value = max(-Y_RANGE, min(Y_RANGE, value))
        return plot_y + plot_h * (0.5 - value / (2 * Y_RANGE))

    out = [
        f'<text x="{x:.1f}" y="{y + 13:.1f}" {FONT} font-size="12" fill="var(--ink)">{html.escape(label)}</text>',
        (
            f'<rect x="{plot_x:.1f}" y="{plot_y:.1f}" width="{plot_w}" height="{plot_h}" '
            'fill="none" stroke="var(--rule)" stroke-width="1"/>'
        ),
    ]
    # Full scale (±1), dashed, and the period boundaries
    for level in (1.0, -1.0):
        out.append(
            f'<line x1="{plot_x:.1f}" y1="{to_y(level):.1f}" x2="{plot_x + plot_w:.1f}" y2="{to_y(level):.1f}" '
            f'stroke="var(--rule)" stroke-width="1" stroke-dasharray="2 3"/>'
        )
    for p in range(1, PERIODS):
        px = plot_x + plot_w * p / PERIODS
        out.append(
            f'<line x1="{px:.1f}" y1="{plot_y:.1f}" x2="{px:.1f}" y2="{plot_y + plot_h:.1f}" '
            f'stroke="var(--rule)" stroke-width="1" stroke-dasharray="2 3"/>'
        )
    out.append(
        f'<line x1="{plot_x:.1f}" y1="{to_y(0):.1f}" x2="{plot_x + plot_w:.1f}" y2="{to_y(0):.1f}" '
        f'stroke="var(--zero)" stroke-width="1"/>'
    )
    step = plot_w / (len(samples) - 1)
    points = simplify(
        [(plot_x + i * step, to_y(v)) for i, v in enumerate(samples)], 0.12
    )
    coordinates = " ".join(f"{px:.2f},{py:.2f}" for px, py in points)
    out.append(
        f'<polyline points="{coordinates}" fill="none" stroke="var(--wave)" stroke-width="1.5" '
        f'stroke-linejoin="round" stroke-linecap="round"/>'
    )
    return out


def figure_svg(description, panels, samples):
    rows = (len(panels) + COLUMNS - 1) // COLUMNS
    width = 2 * MARGIN + COLUMNS * PANEL_W + (COLUMNS - 1) * GAP
    height = 2 * MARGIN + rows * PANEL_H + (rows - 1) * GAP
    out = [
        (
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" '
            f'width="{width}" height="{height}" role="img" '
            f'aria-label="{html.escape(description)}">'
        ),
        f"<title>{html.escape(description)}</title>",
        f"<style>{STYLE}</style>",
        '<rect width="100%" height="100%" rx="8" fill="var(--bg)"/>',
    ]
    for i, (panel, values) in enumerate(zip(panels, samples)):
        column, row = i % COLUMNS, i // COLUMNS
        out += panel_svg(
            MARGIN + column * (PANEL_W + GAP),
            MARGIN + row * (PANEL_H + GAP),
            panel.label,
            values,
        )
    out.append("</svg>")
    return "\n".join(out) + "\n"


def render(executable, jobs):
    result = subprocess.run(
        [str(executable), str(PERIOD), str(PERIODS)],
        input=jobs,
        capture_output=True,
        text=True,
        check=True,
    )
    samples = {}
    for line in result.stdout.splitlines():
        name, *values = line.split()
        samples[name] = [float(v) for v in values]
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument(
        "--build",
        type=Path,
        default=ROOT / "build/tests",
        help="the spec suite's build directory",
    )
    parser.add_argument(
        "--out", type=Path, default=DEFAULT_OUT, help="where to write the SVGs"
    )
    parser.add_argument(
        "--no-build",
        action="store_true",
        help="use VaWaveformRender as it is, without building it",
    )
    args = parser.parse_args()

    if (
        not (args.build / "build.ninja").exists()
        and not (args.build / "Makefile").exists()
    ):
        sys.exit(
            f"No build in {args.build}: configure it first, e.g. cmake -S tests -B {args.build} -G Ninja"
        )
    if not args.no_build:
        subprocess.run(
            ["cmake", "--build", str(args.build), "--target", "VaWaveformRender"],
            check=True,
        )
    # A multi-config build (Ninja Multi-Config) puts it under its configuration's
    # directory: take whichever was built last
    spec = args.build / "spec"
    built = [
        path
        for path in (spec / "VaWaveformRender", *spec.glob("*/VaWaveformRender"))
        if path.is_file()
    ]
    if not built:
        sys.exit(f"No VaWaveformRender under {spec}: build that target first")
    executable = max(built, key=lambda path: path.stat().st_mtime)

    jobs = []
    for name, _, panels in FIGURES:
        jobs += [panel.job(f"{name}.{i}") for i, panel in enumerate(panels)]
    samples = render(executable, "\n".join(jobs) + "\n")

    args.out.mkdir(parents=True, exist_ok=True)
    for name, description, panels in FIGURES:
        values = [samples[f"{name}.{i}"] for i in range(len(panels))]
        path = args.out / f"{name}.svg"
        path.write_text(figure_svg(description, panels, values))
        print(path.relative_to(ROOT) if path.is_relative_to(ROOT) else path)


if __name__ == "__main__":
    main()
