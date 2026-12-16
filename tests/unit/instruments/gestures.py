#!/usr/bin/env python3
"""Runs the gesture tests' random sequences (gesture_tests.cpp, GESTURE_TESTS.md): searches seeds for sequences which fail,
replays one, and shrinks one to the fewest gestures failing the same way.

    gestures.py search FIRST LAST [-j JOBS] [--out DIR]   runs seeds FIRST to LAST, writing each failing seed's
                                                          gestures to DIR/gestures-SEED.txt and its failure to
                                                          DIR/failures.tsv, then a summary
    gestures.py summary DIR                               the summary of a search's failures again
    gestures.py replay FILE [--trace] [--script OUT]      replays a sequence, printing its failure; with --script,
                                                          writing its pads, buttons and turns to OUT as a UI script
    gestures.py shrink FILE                               prints the shortest sequence found which fails as FILE's does

Options for every command: --binary (InstrumentTests), --steps, --gap-ticks, --input-ms, --no-checks (GESTURE_TESTS.md,
"Options"). A command runs the tests' binary as given; to run it under an emulator, put the emulator in --binary's
place with --runner, e.g. --runner "qemu-i386 -L /usr/i686-linux-gnu".
"""

import argparse
import collections
import concurrent.futures
import os
import shlex
import subprocess
import sys
import tempfile

TEST = "GestureTests.RandomGesturesKeepEveryCheck"
DEFAULT_BINARY = os.path.normpath(
    os.path.join(
        os.path.dirname(os.path.abspath(__file__)),
        "../../../build/unit/instruments/InstrumentTests",
    )
)
# Seeds a process runs before the next starts afresh, so what one sequence leaves behind reaches few others.
BATCH = 200


class Runner:
    def __init__(self, args):
        self.command = shlex.split(args.runner or "") + [args.binary, "-t", TEST]
        self.env = {
            "DELUGE_GESTURES_STEPS": str(args.steps),
            "DELUGE_GESTURES_GAP_TICKS": str(args.gap_ticks),
            "DELUGE_GESTURES_INPUT_MS": str(args.input_ms),
            "DELUGE_GESTURES_CHECK": "0" if args.no_checks else "1",
        }
        self.timeout = args.timeout

    def run(self, env):
        """The run's output and how it failed, or None for how if it passed."""
        try:
            result = subprocess.run(
                self.command,
                env=dict(os.environ, **self.env, **env),
                capture_output=True,
                check=False,
                text=True,
                timeout=self.timeout,
            )
        except subprocess.TimeoutExpired as expired:
            err = (
                expired.stderr.decode()
                if isinstance(expired.stderr, bytes)
                else (expired.stderr or "")
            )
            return err, "timeout (a hang?)"
        output = result.stdout + result.stderr
        if result.returncode == 0:
            return output, None
        return output, failure(result.returncode, output)


def failure(returncode, output):
    """How a run failed: the freeze's code or the failed check's message, or the signal which ended it."""
    lines = output.splitlines()
    for i, line in enumerate(lines):
        if "error:" in line and "Failure in" not in line and i + 1 < len(lines):
            return lines[i + 1].strip()
    if returncode < 0:
        return f"signal {-returncode}"
    for signal in (
        "Segmentation fault",
        "Floating point exception",
        "Aborted",
        "Illegal instruction",
    ):
        if signal in output:
            return signal
    return f"exit {returncode}"


def last_seed(output, default):
    started = [int(l.split()[1]) for l in output.splitlines() if l.startswith("seed ")]
    return started[-1] if started else default


def search_range(runner, first, last, out):
    """Runs seeds first to last in batches, each failure's seed run again alone. Returns its failures."""
    found = []
    seed = first
    while seed <= last:
        count = min(BATCH, last - seed + 1)
        output, how = runner.run(
            {"DELUGE_GESTURES_SEED": str(seed), "DELUGE_GESTURES_COUNT": str(count)}
        )
        if how is None:
            seed += count
            continue
        failed = last_seed(output, seed)
        dump = os.path.join(out, f"gestures-{failed}.txt")
        _, alone = runner.run(
            {
                "DELUGE_GESTURES_SEED": str(failed),
                "DELUGE_GESTURES_COUNT": "1",
                "DELUGE_GESTURES_DUMP": dump,
            }
        )
        found.append((failed, how, alone))
        print(
            f"seed {failed}: {how}"
            + ("" if alone == how else f" (alone: {alone or 'passes'})"),
            flush=True,
        )
        seed = failed + 1
    return found


def search(runner, args):
    os.makedirs(args.out, exist_ok=True)
    jobs = max(1, args.jobs)
    size = -(-(args.last - args.first + 1) // jobs)
    ranges = [
        (f, min(f + size - 1, args.last))
        for f in range(args.first, args.last + 1, size)
    ]
    found = []
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for part in pool.map(
            lambda r: search_range(runner, r[0], r[1], args.out), ranges
        ):
            found.extend(part)
    with open(os.path.join(args.out, "failures.tsv"), "a") as f:
        f.writelines(
            f"{seed}\t{how}\t{alone or 'passes'}\n"
            for seed, how, alone in sorted(found)
        )
    summarize(args.out)


def summarize(out):
    path = os.path.join(out, "failures.tsv")
    if not os.path.exists(path):
        print("No failures.")
        return
    alone = collections.defaultdict(list)
    after_others = collections.defaultdict(list)
    with open(path) as f:
        for line in f:
            seed, how, by_itself = line.rstrip("\n").split("\t")
            (after_others if by_itself == "passes" else alone)[
                by_itself if by_itself != "passes" else how
            ].append(int(seed))
    print("Failing on their own (replay and shrink these):")
    for how, seeds in sorted(alone.items(), key=lambda kv: -len(kv[1])):
        print(f"  {len(seeds):5}  {how}   e.g. {out}/gestures-{seeds[0]}.txt")
    if after_others:
        print(
            "Failing only after other seeds in the same process (the harness, not the firmware, until shown otherwise):"
        )
        for how, seeds in sorted(after_others.items(), key=lambda kv: -len(kv[1])):
            print(f"  {len(seeds):5}  {how}   seeds {', '.join(map(str, seeds[:5]))}")


def replay(runner, path, trace, script=None):
    env = {
        "DELUGE_GESTURES_REPLAY": os.path.abspath(path),
        "DELUGE_GESTURES_TRACE": str(trace),
    }
    if script:
        env["DELUGE_GESTURES_SCRIPT"] = os.path.abspath(script)
    output, how = runner.run(env)
    if trace:
        sys.stderr.write(output)
    return how


def replay_lines(runner, setup, gestures):
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as f:
        f.write("\n".join([setup] + gestures) + "\n")
    try:
        return replay(runner, f.name, 0)
    finally:
        os.unlink(f.name)


def shrink(runner, path):
    with open(path) as f:
        lines = [l for l in f.read().splitlines() if l.strip()]
    # "noop" lines are kept: each is a gap in which playback goes on.
    setup, gestures = lines[0], lines[1:]
    target = replay_lines(runner, setup, gestures)
    if target is None:
        sys.exit(f"{path} doesn't fail")
    print(f"shrinking a sequence which fails with: {target}", file=sys.stderr)
    fails = lambda candidate: replay_lines(runner, setup, candidate) == target
    # Delta debugging: drop ever smaller chunks, then single gestures.
    chunks = 2
    while len(gestures) >= 2:
        size = max(1, len(gestures) // chunks)
        for start in range(0, len(gestures), size):
            candidate = gestures[:start] + gestures[start + size :]
            if candidate and fails(candidate):
                gestures = candidate
                chunks = max(chunks - 1, 2)
                break
        else:
            if size == 1:
                break
            chunks = min(chunks * 2, len(gestures))
    i = 0
    while i < len(gestures):
        candidate = gestures[:i] + gestures[i + 1 :]
        if candidate and fails(candidate):
            gestures = candidate
        else:
            i += 1
    print(f"fails with: {target}", file=sys.stderr)
    print("\n".join([setup] + gestures))


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "--binary", default=DEFAULT_BINARY, help="the InstrumentTests binary"
    )
    parser.add_argument(
        "--runner", help="a command to run the binary with, e.g. an emulator"
    )
    parser.add_argument(
        "--steps", type=int, default=300, help="gestures a sequence has (default 300)"
    )
    parser.add_argument(
        "--gap-ticks",
        type=int,
        default=2,
        help="time between gestures, in ticks (default 2)",
    )
    parser.add_argument(
        "--input-ms",
        type=int,
        default=20,
        help="milliseconds between a gesture's inputs (default 20)",
    )
    parser.add_argument(
        "--no-checks", action="store_true", help="look only for freezes and crashes"
    )
    parser.add_argument(
        "--timeout",
        type=int,
        default=1800,
        help="seconds before a run counts as a hang",
    )
    commands = parser.add_subparsers(dest="command", required=True)
    searching = commands.add_parser("search")
    searching.add_argument("first", type=int)
    searching.add_argument("last", type=int)
    searching.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1)
    searching.add_argument("--out", default="gestures-search")
    summary = commands.add_parser("summary")
    summary.add_argument("out")
    replaying = commands.add_parser("replay")
    replaying.add_argument("file")
    replaying.add_argument(
        "--trace",
        type=int,
        default=2,
        help="1: each gesture and its inputs; 2: also the state before it",
    )
    replaying.add_argument(
        "--script", help="a file to write the sequence's inputs to, as a UI script"
    )
    shrinking = commands.add_parser("shrink")
    shrinking.add_argument("file")
    args = parser.parse_args()
    runner = Runner(args)
    if args.command == "search":
        search(runner, args)
    elif args.command == "summary":
        summarize(args.out)
    elif args.command == "replay":
        print(replay(runner, args.file, args.trace, args.script) or "passes")
    else:
        shrink(runner, args.file)


if __name__ == "__main__":
    main()
