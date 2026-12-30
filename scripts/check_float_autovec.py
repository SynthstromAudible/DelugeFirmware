#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""No float loop in the firmware is left scalar by Clang's ARMv7 float rule.

On ARMv7, Clang's loop vectorizer puts a float loop on NEON only when every float operation in it carries all the
fast-math flags (NEON flushes denormals, so it treats float vectorization as unsafe), or when the loop says
`#pragma clang loop vectorize(enable)`. No float flag short of -ffast-math lets it (the build sets none), so such a
loop stays scalar silently, and the vectorizer's only trace is the remark "loop not vectorized due to unsafe FP
support". A float reduction (a sum, a dot product) also needs its additions reordered, which a target without the
NEON gate reports as "cannot prove it is safe to reorder floating-point operations"; the check counts both.

This check compiles every Release translation unit of the device build (its compile_commands.json, configuring the
tree with `./dbt configure` first if it has none, then building the module maps and modules the units import) to nothing with -Rpass-analysis=loop-vectorize, without -flto=thin
so that each unit's own pipeline vectorizes (ThinLTO defers it to the link), and fails on any such remark. A loop it
names either gets DELUGE_VECTORIZE_FLOAT_LOOP (dsp/core/vectorize.h: the vectorize(enable) pragma on an optimised
ARMv7 build; its lanes then flush denormals, as every NEON float op does, and a reduction's sum is reordered into
lanes, so it rounds differently) or, where vectorizing it gains nothing or the sum's order must hold,
`#pragma clang loop vectorize(disable) interleave(disable)`.

Usage:
    scripts/check_float_autovec.py              # every Release unit, exit 1 on a remark
    scripts/check_float_autovec.py FILE...      # only the units compiling these sources (.c/.cc/.cpp); a source in a
                                                # unity build is in its unity_*.cxx unit, so name that or run them all
    scripts/check_float_autovec.py -j 8         # parallel compiles (default 16)

Gate float-autovec:
    no loop in a Release translation unit of the device build draws Clang's "loop not vectorized due to unsafe FP
    support" or "cannot prove it is safe to reorder floating-point operations" remark: every float loop the
    vectorizer could take is vectorized, or marked DELUGE_VECTORIZE_FLOAT_LOOP or
    `#pragma clang loop vectorize(disable) interleave(disable)`
"""

from __future__ import annotations

import argparse
import re
import shlex
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from tidy_scope import current_database, tree_lock

ROOT = Path(__file__).resolve().parent.parent
COMMANDS = ROOT / "build" / "compile_commands.json"
# The vectorizer's two float refusals: ARMv7's NEON gate (checked first, so on this target a reduction draws it too),
# and the reordering a reduction needs, which a target without that gate reports.
REMARK = re.compile(
    r"^(?P<file>[^:\n]+):(?P<line>\d+):(?P<col>\d+): remark: loop not vectorized: (?:loop not vectorized "
    r"due to unsafe FP support|cannot prove it is safe to reorder floating-point operations)",
    re.MULTILINE,
)
SOURCES = (".c", ".cc", ".cpp", ".cxx", ".cppm")
# Flags dropped from a unit's command: its output and dependency files, ThinLTO (vectorization would wait for the
# link) and the diagnostics' presentation.
DROPPED = {
    "-flto=thin",
    "-fcolor-diagnostics",
    "-fansi-escape-codes",
    "-fdiagnostics-parseable-fixits",
}
DROPPED_WITH_VALUE = {"-o", "-MF", "-MT", "-MQ"}
DROPPED_PREFIXES = ("-MD", "-MMD")


def release_units(commands: list[dict]) -> list[dict]:
    """The Release configuration's C and C++ units (the multi-config tree lists each unit once per configuration).

    A synthesized target's compile of a module interface (`--precompile`: a BMI for importers whose flags differ from
    the module's own) emits no code, so it has no loop to report. It is left out, and so is its module map: CMake writes
    a synthesized target in every configuration though its importers reach it only in some, and in the others its map
    may name two builds of one module (each found through a different link), which Clang cannot load together. The BMIs the
    Release importers do reach come from their own maps."""
    return [
        e
        for e in commands
        if 'CMAKE_INTDIR=\\"Release\\"' in e.get("command", "")
        or 'CMAKE_INTDIR="Release"' in e.get("command", "")
        if e["file"].endswith(SOURCES)
        if "--precompile" not in shlex.split(e["command"])
    ]


def prerequisites(units: list[dict]) -> list[str]:
    """What the build must make before @p units compile on their own, as ninja targets of the tree: each unit's module
    map (its `@….modmap` argument, written by its target's dependency scan) and the object of every module interface
    among them, whose compile writes the module (BMI) the maps name; each relative to the tree, as ninja names them.
    A tree without modules needs none."""
    needed = set()
    for entry in units:
        needed.update(
            token[1:]
            for token in shlex.split(entry["command"])
            if token.startswith("@") and token.endswith(".modmap")
        )
        if entry["file"].endswith(".cppm"):
            output = Path(entry["directory"], entry["output"])
            needed.add(str(output.relative_to(entry["directory"])))
    return sorted(needed)


def build(targets: list[str]) -> subprocess.CompletedProcess:
    """@p targets built in the device tree's Release configuration."""
    return subprocess.run(
        [
            "cmake",
            "--build",
            str(COMMANDS.parent),
            "--config",
            "Release",
            "--",
            *targets,
        ],
        capture_output=True,
        text=True,
        check=False,
    )


def imported_modules(targets: list[str]) -> list[str]:
    """The module files (BMIs) the module maps among @p targets name, as ninja targets of the tree. A map names the
    build's own BMI of each module it imports, or the one CMake synthesizes for importers whose flags differ from the
    module's (`<target>@synth_<n>`); no unit's object depends on a synthesized BMI until the build reaches it, so each
    is built here, once the maps exist."""
    modules = set()
    for target in targets:
        if not target.endswith(".modmap"):
            continue
        for line in (COMMANDS.parent / target).read_text().splitlines():
            if line.startswith("-fmodule-file="):
                modules.add(line.split("=", 2)[2].strip('"'))
    return sorted(modules)


def remark_command(
    command: str, directory: str | Path = ".", module_output: str = "/dev/null"
) -> list[str]:
    """@p command compiling to nothing with the vectorizer's analysis remarks, its own warnings silenced.

    A module map (`@….modmap`, relative to the unit's @p directory) is read in place, and a module interface's
    `-fmodule-output=` goes to @p module_output: its own BMI is the build's, which other units load while this one
    compiles."""
    out: list[str] = []
    skip = False
    tokens: list[str] = []
    for token in shlex.split(command):
        if token.startswith("@") and token.endswith(".modmap"):
            tokens += [
                f"-fmodule-output={module_output}"
                if t.startswith("-fmodule-output")
                else t
                for t in shlex.split(Path(directory, token[1:]).read_text())
            ]
        else:
            tokens.append(token)
    for token in tokens:
        if skip:
            skip = False
            continue
        if token in DROPPED_WITH_VALUE:
            skip = True
            continue
        if token in DROPPED or token.startswith(DROPPED_PREFIXES):
            continue
        out.append(token)
    return [*out, "-o", "/dev/null", "-w", "-Rpass-analysis=loop-vectorize"]


def remarks(output: str, root: Path = ROOT) -> set[str]:
    """Each float refusal in @p output (unsafe FP support, or a reduction it may not reorder) as a path relative to
    @p root, with its line and column."""
    found = set()
    for m in REMARK.finditer(output):
        path = Path(m["file"])
        try:
            path = path.resolve().relative_to(root)
        except ValueError:
            pass
        found.add(f"{path}:{m['line']}:{m['col']}")
    return found


def compile_unit(entry: dict) -> tuple[str, int, str]:
    with tempfile.TemporaryDirectory() as scratch:
        run = subprocess.run(
            remark_command(
                entry["command"], entry["directory"], f"{scratch}/module.pcm"
            ),
            cwd=entry["directory"],
            capture_output=True,
            text=True,
            check=False,
        )
    return entry["file"], run.returncode, run.stderr


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument(
        "files", nargs="*", help="only the units compiling these sources"
    )
    parser.add_argument("-j", "--jobs", type=int, default=16)
    args = parser.parse_args()

    if not COMMANDS.exists():
        subprocess.run([str(ROOT / "dbt"), "configure"], cwd=ROOT, check=True)
    database = current_database(COMMANDS)
    if isinstance(database, str):
        print(f"float-autovec: {database}", file=sys.stderr)
        return 1
    units = release_units(database)
    if args.files:
        wanted = {str(Path(f).resolve()) for f in args.files if f.endswith(SOURCES)}
        units = [e for e in units if str(Path(e["file"]).resolve()) in wanted]
    if not units:
        print("float-autovec: no Release units to check")
        return 0

    needed = prerequisites(units)
    if needed:
        with tree_lock(COMMANDS.parent):
            built = build(needed)
            if not built.returncode:
                modules = imported_modules(needed)
                if modules:
                    built = build(modules)
        if built.returncode:
            print(
                f"float-autovec: could not build the modules the units import:\n{built.stdout}{built.stderr}",
                file=sys.stderr,
            )
            return 1

    found: set[str] = set()
    failed: list[str] = []
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for file, code, stderr in pool.map(compile_unit, units):
            if code != 0:
                failed.append(f"{file}:\n{stderr.strip()}")
            found |= remarks(stderr)
    for failure in failed:
        print(f"float-autovec: could not compile {failure}", file=sys.stderr)
    for site in sorted(found):
        print(
            f"{site}: a float loop Clang leaves scalar (unsafe FP support); mark it "
            "DELUGE_VECTORIZE_FLOAT_LOOP (dsp/core/vectorize.h), or `#pragma clang loop vectorize(disable) interleave(disable)`"
        )
    print(f"float-autovec: {len(units)} units, {len(found)} loops left scalar")
    return 1 if found or failed else 0


if __name__ == "__main__":
    sys.exit(main())
