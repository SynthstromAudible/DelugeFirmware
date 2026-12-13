#!/usr/bin/env python3
"""Which of the firmware's functions and edges a fuzzer's corpus reaches, by source directory (FUZZING.md, "Coverage").

    fuzz_coverage.py FUZZER CORPUS... [--runner CMD] [--symbolizer llvm-symbolizer] [--depth 3]
                                      [--uncovered DIR] [--json OUT]

Runs the fuzzer once over the corpus with -print_coverage=1, looks each function up in the fuzzer's debug information,
and prints, for each directory of src/deluge to the depth given, the functions reached of those built and the edges
reached of those in them. --uncovered lists the functions of a directory (or file) no input reached, most edges
first: where a new gesture or scenario would reach most. --json writes every function's counts, to compare runs.
"""

import argparse
import collections
import json
import re
import shlex
import subprocess
import sys

LINE = re.compile(r"^(UN)?COVERED_FUNC: hits: (\d+) edges: (\d+)/(\d+) (0x[0-9a-f]+)")


def coverage(fuzzer, corpus, runner):
    command = (
        shlex.split(runner)
        + [fuzzer, "-runs=0", "-print_coverage=1", "-close_fd_mask=1"]
        + corpus
    )
    out = subprocess.run(
        command,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        check=False,
    ).stdout
    functions = []
    for line in out.splitlines():
        m = LINE.match(line)
        if m:
            functions.append(
                {
                    "hits": int(m[2]),
                    "covered": int(m[3]),
                    "edges": int(m[4]),
                    "pc": m[5],
                }
            )
    if not functions:
        sys.exit(
            "no coverage printed: is fuzz_symbolizer.cpp linked in?\n" + out[-2000:]
        )
    return functions


def symbolize(fuzzer, functions, symbolizer):
    """Each function's name and source file, from the fuzzer's debug information."""
    addresses = "\n".join(f["pc"] for f in functions) + "\n"
    out = subprocess.run(
        [
            symbolizer,
            "--obj",
            fuzzer,
            "--functions=linkage",
            "--demangle",
            "--no-inlines",
        ],
        input=addresses,
        stdout=subprocess.PIPE,
        text=True,
        check=False,
    ).stdout
    # llvm-symbolizer answers each address with its function, its file:line:column, and a blank line.
    blocks = [b.split("\n") for b in out.strip("\n").split("\n\n")]
    for f, block in zip(functions, blocks):
        f["function"] = block[0] if block else "?"
        location = block[1] if len(block) > 1 else "?"
        f["file"] = location.rsplit(":", 2)[0]


def directory(path, depth):
    """The directory of src/deluge a file is in, to the depth given, or None if it isn't the firmware's."""
    marker = "/src/deluge/"
    i = path.find(marker)
    if i < 0:
        return None
    parts = path[i + len(marker) :].split("/")[:-1]
    return "/".join(parts[:depth]) or "."


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("fuzzer")
    parser.add_argument("corpus", nargs="+")
    parser.add_argument(
        "--runner", default="", help='e.g. "qemu-i386 -L /usr/i686-linux-gnu"'
    )
    parser.add_argument("--symbolizer", default="llvm-symbolizer")
    parser.add_argument("--depth", type=int, default=3)
    parser.add_argument("--uncovered", help="a directory or file under src/deluge")
    parser.add_argument("--json")
    a = parser.parse_args()

    functions = coverage(a.fuzzer, a.corpus, a.runner)
    symbolize(a.fuzzer, functions, a.symbolizer)
    if a.json:
        with open(a.json, "w") as out:
            json.dump(functions, out)

    totals = collections.defaultdict(lambda: [0, 0, 0, 0])
    for f in functions:
        d = directory(f["file"], a.depth)
        if d is None:
            continue
        t = totals[d]
        t[0] += f["hits"] > 0
        t[1] += 1
        t[2] += f["covered"]
        t[3] += f["edges"]
    reached = sum(t[2] for t in totals.values())
    built = sum(t[3] for t in totals.values())
    print(
        f"firmware edges reached: {reached} of {built} ({100 * reached / max(built, 1):.1f}%)\n"
    )
    print(f"{'directory':44} {'functions':>13} {'edges':>15} {'%':>6}")
    for d, (fr, fn, er, en) in sorted(
        totals.items(), key=lambda kv: -(kv[1][3] - kv[1][2])
    ):
        print(f"{d:44} {fr:>6}/{fn:<6} {er:>7}/{en:<7} {100 * er / max(en, 1):>5.1f}")

    if a.uncovered:
        print(f"\nfunctions under {a.uncovered} no input reached, most edges first:")
        missed = [
            f
            for f in functions
            if f["hits"] == 0 and ("/src/deluge/" + a.uncovered) in f["file"]
        ]
        for f in sorted(missed, key=lambda f: -f["edges"]):
            print(
                f"{f['edges']:>6}  {f['function']}  {f['file'].split('/src/deluge/')[-1]}"
            )


if __name__ == "__main__":
    main()
