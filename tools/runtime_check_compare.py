#!/usr/bin/env python3
"""Compares the runtime self-check of two DSP bench runs (src/deluge/bench/runtime_check.h).

Usage: runtime_check_compare.py A.json B.json

Each argument is a run tools/dsp_bench.py wrote, of an image built with DELUGE_RUNTIME_CHECK. The self-check's lines
are its `rtcheck_*` info keys: a hash per group of library results, compared across the two runs, and for each sweep
a `*_failures` count of results the image itself found wrong, which must be 0 in each run. Prints each group whose hash
differs or that only one run has, and each nonzero failure count, and exits 1 if there is any (or if either run has
no rtcheck_ key); otherwise 0. A `*_out_of_range` group's results are ones the C standard leaves unspecified (rounding
a NaN, an infinity or a value past the result type), so a difference there is printed but passes.
"""

import argparse
import json
import sys
from pathlib import Path

PREFIX = "rtcheck_"
FAILURES = "_failures"
UNSPECIFIED = "_out_of_range"


def checks(path: Path) -> dict[str, str]:
    """The rtcheck_ info keys of the run at `path`."""
    info = json.loads(path.read_text())["meta"]["info"]
    return {k: v for k, v in info.items() if k.startswith(PREFIX)}


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("a", type=Path)
    ap.add_argument("b", type=Path)
    args = ap.parse_args(argv)
    a, b = checks(args.a), checks(args.b)
    if not a or not b:
        print(
            f"no {PREFIX} keys in {args.a if not a else args.b}: was it built with DELUGE_RUNTIME_CHECK?"
        )
        return 1
    differing = [k for k in sorted(a.keys() | b.keys()) if a.get(k) != b.get(k)]
    for key in differing:
        note = (
            " (unspecified: passes)"
            if key.endswith(UNSPECIFIED) and key in a and key in b
            else ""
        )
        print(f"{key}: {a.get(key, 'missing')} != {b.get(key, 'missing')}{note}")
    differing = [
        k for k in differing if not (k.endswith(UNSPECIFIED) and k in a and k in b)
    ]
    failing = [
        (name, key, value)
        for name, run in ((args.a, a), (args.b, b))
        for key, value in sorted(run.items())
        if key.endswith(FAILURES) and int(value, 16) != 0
    ]
    for name, key, value in failing:
        print(f"{name}: {key} = {int(value, 16)}")
    if differing or failing:
        return 1
    print(f"{len(a)} groups agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
