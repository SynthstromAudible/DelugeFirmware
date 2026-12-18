#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Whether `./dbt test --since` selects every gate a change breaks: break a file, run the whole pr tier, and compare.

Each break in BREAKS is a small edit to one source file (an early return of a wrong value, a flipped constant) that
compiles. For each, the script applies it, lists what `./dbt test --since HEAD` selects, runs the whole pr tier, and
restores the file. A gate that fails without being selected is an escape: the areas or tests/reach.toml are drawn too
narrow for it. Exit 1 on any escape, or when a break fails nothing (it proves nothing then; pick another).

Costs one whole pr tier per break. Run it from a clean tree: it refuses uncommitted changes, since it restores the files
it breaks with `git checkout`.

Usage:
    tools/since_breakage_check.py [--jobs N] [--only INDEX...] [--log-dir DIR]
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


@dataclass(frozen=True)
class Break:
    path: str
    old: str
    new: str


# Spread over the UI, the legacy GUI, the DSP, the synth, storage and the model, each a function coverage shows some
# gate executing (tests/reach.toml), and each file reached by some recorded gates but not all.
BREAKS: list[Break] = [
    Break("src/ui/views/grid/playhead.cpp", "\tif (d.paint) {", "\tif (!d.paint) {"),
    Break(
        "src/ui/scenes/services/clip_composite.cpp",
        "\tsize_t n = 0;\n\tfor (size_t i = 0; i < from.size()",
        "\tsize_t n = 1;\n\tfor (size_t i = 0; i < from.size()",
    ),
    Break(
        "src/deluge/gui/ui/shell_host/mpe_capture.cpp",
        "\tif (slot >= note_edit::kSlots) {\n\t\treturn;\n\t}\n\tcaptures[slot]",
        "\tif (slot < note_edit::kSlots) {\n\t\treturn;\n\t}\n\tcaptures[slot]",
    ),
    Break(
        "src/deluge/gui/l10n/error_messages.cpp",
        "\tswitch (error) {",
        "\tswitch (Error::INSUFFICIENT_RAM) {",
    ),
    Break(
        "src/dsp/fixed/delay/delay_processor.cpp",
        ".ping_pong = settings.ping_pong,",
        ".ping_pong = !settings.ping_pong,",
    ),
    Break(
        "src/synth/sources/va/va_shapes.cpp",
        "const bool pulse_wave = (controls.pulse_width != 0);\n\tconst uint32_t square_pulse_width",
        "const bool pulse_wave = (controls.pulse_width == 0);\n\tconst uint32_t square_pulse_width",
    ),
    Break(
        "src/synth/engines/fm_engine.cpp",
        "\tstd::ranges::copy(modulator_volume, modulator_amplitude_last_time_.begin());",
        "\t(void)modulator_volume;",
    ),
    Break(
        "src/deluge/storage/multi_range/multi_wave_table_range.cpp",
        "\treturn static_cast<AudioFileHolder*>(&waveTableHolder);",
        "\treturn nullptr;",
    ),
    Break(
        "src/deluge/storage/value_serializer.cpp",
        "\twrite(closing());\n\tauto tree",
        "\twrite(closing());\n\twrite(closing());\n\tauto tree",
    ),
    Break(
        "src/deluge/model/action/clip_view_state.cpp",
        "\tif (clip.type != ClipType::INSTRUMENT) {\n\t\treturn std::nullopt;",
        "\tif (clip.type == ClipType::INSTRUMENT) {\n\t\treturn std::nullopt;",
    ),
    Break(
        "src/project/param_codec.cpp",
        "named.routes = named.routes || tag == kRouteAmountsTag;",
        "named.routes = named.routes || tag != kRouteAmountsTag;",
    ),
]

LISTED = re.compile(r"^(?:OK |-- ) (\S+)")
FAILED = re.compile(r"^\s+FAIL\s+(\S+)")


def selected(dbt: list[str]) -> set[str]:
    """The gates `--since HEAD` selects for the working tree's changes."""
    out = subprocess.run(
        [*dbt, "test", "--list", "--since", "HEAD"],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    return {m.group(1) for line in out.splitlines() if (m := LISTED.match(line))}


def failed(dbt: list[str], jobs: int, log: Path) -> set[str] | None:
    """The pr tier's failing gates, or None when the run printed no summary."""
    with log.open("w") as out:
        subprocess.run(
            [*dbt, "test", *(["-j", str(jobs)] if jobs else [])],
            cwd=ROOT,
            # Compiling is what runs out of memory: builds at 8 unless the caller set a width; the tests run one per
            # CPU, dbt test's default.
            env={"CMAKE_BUILD_PARALLEL_LEVEL": "8", "CARGO_BUILD_JOBS": "8"}
            | os.environ,
            stdout=out,
            stderr=subprocess.STDOUT,
            check=False,
        )
    text = log.read_text(errors="replace")
    if "\n== summary" not in text:
        return None
    return {
        m.group(1)
        for line in text.split("\n== summary", 1)[1].splitlines()
        if (m := FAILED.match(line))
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument(
        "--jobs", type=int, default=0, help="tests at once (default: one per CPU)"
    )
    parser.add_argument(
        "--only", type=int, nargs="*", help="the BREAKS indexes to run (default: all)"
    )
    parser.add_argument(
        "--log-dir", type=Path, default=ROOT / "build" / "since-breakage"
    )
    args = parser.parse_args()
    if subprocess.run(
        ["git", "status", "--porcelain", "--untracked-files=no"],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip():
        print(
            "since_breakage_check: commit or set aside your changes first",
            file=sys.stderr,
        )
        return 2
    args.log_dir.mkdir(parents=True, exist_ok=True)
    dbt = [str(ROOT / "dbt")]
    # A gate that fails on the unbroken tree says nothing about a break: the clean run finds those, and every verdict
    # leaves them out.
    already = failed(dbt, args.jobs, args.log_dir / "clean.log")
    if already is None:
        print(
            f"the clean pr tier printed no summary (log: {args.log_dir / 'clean.log'})"
        )
        return 1
    if already:
        print(
            f"failing before any break, left out: {', '.join(sorted(already))}",
            flush=True,
        )
    bad = 0
    for i, b in enumerate(BREAKS):
        if args.only and i not in args.only:
            continue
        path = ROOT / b.path
        text = path.read_text()
        if text.count(b.old) != 1:
            print(f"[{i}] {b.path}: the text to break is not there exactly once")
            bad += 1
            continue
        try:
            path.write_text(text.replace(b.old, b.new))
            chosen = selected(dbt)
            broken = failed(dbt, args.jobs, args.log_dir / f"break-{i}.log")
            if broken is not None:
                broken -= already
        finally:
            subprocess.run(["git", "checkout", "--", b.path], cwd=ROOT, check=True)
        if broken is None:
            print(
                f"[{i}] {b.path}: the pr tier printed no summary (log: {args.log_dir / f'break-{i}.log'})"
            )
            bad += 1
        elif not broken:
            print(f"[{i}] {b.path}: the break failed no gate; it proves nothing")
            bad += 1
        elif escapes := sorted(broken - chosen):
            print(
                f"[{i}] {b.path}: ESCAPES {', '.join(escapes)} (failed {len(broken)}, selected {len(chosen)})"
            )
            bad += 1
        else:
            print(
                f"[{i}] {b.path}: ok, failed {len(broken)}, all among the {len(chosen)} selected",
                flush=True,
            )
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
