"""Plays the screen tests on two firmware images in the emulator delugemu, and compares what they show.

Usage: check_screens.py --cmake <deluge.elf> --robin-image <deluge.elf> --cards <folder> [--delugemu <checkout>]
                        [--jobs <number>] [--longest <seconds>] [<flow> ...]

A flow boots the image, presses buttons, pads and encoders, and records the display, the pads, the LEDs and the MIDI
output at several moments, each for a while. Two images of the same code are not alike to the millisecond. So both must
have looked the same at some time around each moment, but for how far a text has scrolled. Where they have not, CMake's
image plays the flow again, a little later each time.
"""

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import common
from common import ROOT, need

FLOWS = "tests/ui-scripts/flows"
# Those that show the rows of a new kit, which get random colours. In them, only which pads are lit is compared.
RANDOM_COLOURS = {
    "cm03-song-macros",
    "i01-instrument-clip-kit",
    "p30-performance-exits",
}
# How many dots further a text may have scrolled.
SCROLLED = 8
# By how many milliseconds to delay a flow, to see something else in the time that it takes to look.
DELAYS = [3, 11, 19, 37, 53, 71]


def flows_of(names, longest, cards):
    """The scripts of the flows `names`, or of all up to `longest` seconds, and those whose cards are missing."""
    sys.path.insert(0, str(ROOT / "tools"))
    from ui_flows import cards as headers
    from ui_flows.flow import parse_script

    known = {path.stem: path for path in sorted((ROOT / FLOWS).glob("*.txt"))}
    need(
        set(names) <= known.keys(),
        f"there is no flow {sorted(set(names) - known.keys())}",
    )
    names = names or [
        name
        for name, path in known.items()
        if parse_script(path)[-1][0] <= longest * 1000
    ]
    chosen, missing = [], []
    for name in names:
        of = headers.cards(known[name])
        there = all(
            not headers.is_content(c)
            or (cards / c.removeprefix(headers.CONTENT)).exists()
            for c in of
        )
        (chosen if there else missing).append(known[name])
    return chosen, missing


def play(image, out, flows, delugemu, cards, jobs):
    """Plays `flows` on `image`, and returns {flow and card: what became of it}."""
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    command = [
        sys.executable,
        "tools/ui_flows.py",
        "run",
        "--backend",
        "emu",
        "--build",
        image,
        "--out",
        out,
    ]
    command += ["--delugemu", delugemu, "-j", jobs, *flows]
    environment = {
        **os.environ,
        "DELUGE_CONTENT_CARDS": str(cards),
        "DELUGEMU_ROOT": str(delugemu),
    }
    with open(out / "run.log", "w") as log:
        subprocess.run(
            [str(part) for part in command],
            cwd=ROOT,
            env=environment,
            stdout=log,
            stderr=log,
            check=False,
        )
    results = out / "results.json"
    need(results.exists(), f"the flows did not run; see {out / 'run.log'}")
    # What the emulator leaves is large, and only of use where a flow failed.
    legs = {
        leg: result["status"]
        for leg, result in json.loads(results.read_text())["legs"].items()
    }
    for leg, status in legs.items():
        if status == "ok":
            shutil.rmtree(out / ".work" / leg, ignore_errors=True)
    return legs


def shown(run, leg, moment):
    """{part of the panel: all that it showed} around `moment`."""
    from ui_flows import compare, snapshot

    panels = snapshot.read(run / leg, moment)
    parts = compare.parts(panels)
    # Two texts may scroll at once, each at its own pace. So each line of the display counts by itself.
    del parts["oled0"]
    for panel in panels.panels:
        for line, dots in enumerate(panel.oleds[0]):
            parts.setdefault(f"display line {line}", set()).add(dots)
    if leg.split("@")[0] in RANDOM_COLOURS:
        parts["pads"] = {
            str([pad[:2] for pad in json.loads(pads)]) for pads in parts["pads"]
        }
    return parts


def alike(first, second):
    """Whether both have shown the same, or a line of the display where a text has scrolled a little further."""
    return bool(first & second) or any(
        scrolled(a, b) or scrolled(b, a)
        for a in first
        for b in second
        if type(a) is type(b) is tuple
    )


def scrolled(line, further):
    """Whether what differs between two lines is a text, which is a few dots further to the left in one."""
    at = [column for column, (a, b) in enumerate(zip(line, further)) if a != b]
    text, moved = line[at[0] : at[-1] + 1], further[at[0] : at[-1] + 1]
    return any(
        text[by:] == moved[:-by] for by in range(1, min(SCROLLED, len(text) // 4) + 1)
    )


def differences(one, other, moments):
    """{(flow and card, moment): the parts that never look the same in both runs}."""
    found = {}
    for leg, moment in moments:
        first, second = shown(one, leg, moment), shown(other, leg, moment)
        dark = {"off"}  # an LED that is never lit is not in the list
        parts = first.keys() | second.keys()
        differ = [
            part
            for part in parts
            if not alike(first.get(part, dark), second.get(part, dark))
        ]
        if differ:
            found[leg, moment] = sorted(differ)
    return found


def later(flows, milliseconds, folder):
    """The scripts `flows` in `folder`, with each step that much later."""
    folder.mkdir(parents=True)
    for flow in flows:
        text = re.sub(
            r"^\d+",
            lambda time: str(int(time[0]) + milliseconds),
            flow.read_text(),
            flags=re.MULTILINE,
        )
        (folder / flow.name).write_text(text)
    return [folder / flow.name for flow in flows]


def compare_images(scratch, cmake, robin, flows, delugemu, cards, jobs):
    """Plays `flows` on both images. Fails if one fails with Robin's only, or shows what it never does with CMake's."""
    runs = [scratch / "cmake", scratch / "robin"]
    theirs, ours = (
        play(image, run, flows, delugemu, cards, jobs)
        for image, run in zip([cmake, robin], runs)
    )
    from ui_flows import snapshot

    works = {leg for leg, status in theirs.items() if status == "ok"}
    for leg in sorted(theirs.keys() - works):
        print(f"not compared, since it fails with CMake's image: {leg}: {theirs[leg]}")
    lines = [f"  {leg}: {ours[leg]}" for leg in sorted(works) if ours[leg] != "ok"]
    need(not lines, "with Robin's image only, these fail:\n" + "\n".join(lines))
    moments = {(leg, name) for leg in works for name in snapshot.names(runs[0] / leg)}
    need(
        moments
        == {(leg, name) for leg in works for name in snapshot.names(runs[1] / leg)},
        "the steps differ",
    )
    need(moments, "there is nothing to compare")

    differ = differences(*runs, moments)
    once = len(differ)
    # Time is no reason for more than a few.
    for delay in DELAYS if once < len(moments) / 4 else []:
        if differ:
            again = [
                flow
                for flow in flows
                if any(leg.startswith(f"{flow.stem}@") for leg, _ in differ)
            ]
            run = scratch / f"cmake-{delay}"
            played = play(
                cmake,
                run,
                later(again, delay, scratch / f"flows-{delay}"),
                delugemu,
                cards,
                jobs,
            )
            left = [(leg, moment) for leg, moment in differ if played[leg] == "ok"]
            same = set(left) - differences(run, runs[1], left).keys()
            differ = {at: parts for at, parts in differ.items() if at not in same}
    lines = [
        f"  {leg}, {moment}: {', '.join(parts[:4])}"
        for (leg, moment), parts in sorted(differ.items())
    ]
    need(
        not lines,
        f"CMake's image never shows this (see {scratch}):\n" + "\n".join(lines),
    )
    print(
        f"{len(works)} flows look the same at {len(moments)} moments, {once} of them only if CMake's start later"
    )


def main():
    parser = common.arguments(__doc__)
    parser.add_argument(
        "flows", nargs="*", help="the names of flows; else all that are short enough"
    )
    parser.add_argument(
        "--longest",
        type=int,
        default=15,
        help="how many seconds a flow may take on the device",
    )
    parser.add_argument("--cmake", type=Path, required=True, help="CMake's image")
    parser.add_argument("--robin-image", type=Path, required=True)
    parser.add_argument(
        "--delugemu",
        type=Path,
        default=os.environ.get("DELUGEMU_ROOT"),
        help="a built checkout of it",
    )
    parser.add_argument(
        "--cards",
        type=Path,
        required=True,
        help="the folder with the memory cards that the tests name",
    )
    parser.set_defaults(jobs=(os.cpu_count() or 1) // 4 or 1)
    options = parser.parse_args()
    need(options.delugemu, "say where delugemu is, with --delugemu")
    scratch = options.scratch.resolve() / "screens"
    shutil.rmtree(scratch, ignore_errors=True)
    cards = options.cards.resolve()
    flows, missing = flows_of(options.flows, options.longest, cards)
    if missing:
        print(f"left out {len(missing)} flows, whose cards are not in {cards}")
    need(flows, "there are no flows left")
    images = options.cmake.resolve(), options.robin_image.resolve()
    where = options.delugemu.resolve(), cards, options.jobs
    compare_images(scratch / "runs", *images, flows, *where)
    print("all checks passed")


if __name__ == "__main__":
    main()
