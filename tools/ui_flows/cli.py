"""The ui_flows command line (tools/ui_flows.py).

    ui_flows.py run --backend host|emu|device --build BUILD --out DIR [-j N] [--store DIR] FLOW_OR_DIR...
    ui_flows.py compare --a DIR --b DIR --out DIR
    ui_flows.py compare --backend B --a BUILD --b BUILD --out DIR [-j N] [--store DIR] FLOW_OR_DIR...
    ui_flows.py compare --a-backend B1 --b-backend B2 --build BUILD --out DIR [-j N] [--store DIR] FLOW_OR_DIR...
    ui_flows.py worktree REV [-j N] [--store DIR]

`run` plays every flow (a directory stands for its `*.txt`) once per card its header names, writing each leg's
snapshots to DIR/<leg>/ in the text form (ui_flows/snapshot.py); BUILD is a golden_vt_render binary for the host
backend and a firmware ELF for the emulator and the device. `compare` compares two runs already made, or makes them
first into DIR/a and DIR/b: two builds on one backend, or one firmware ELF on the emulator and the device (each run's
results.json names its backend, and two backends compare across them, ui_flows/compare.py). Its last line is
`UI-FLOWS legs=<n> snapshots=<m> differ=<k> failed=<f>`, and every differing snapshot and failed leg is in
DIR/diff.txt. `worktree` builds golden_vt_render at REV and prints its path last.

Exit codes: `run` 0, or 2 when a leg failed; `compare` 0 when every snapshot is the same, 1 when one differs, 2 when a
leg failed; 3 for a usage or setup error (bad arguments, two flows with one name, two cards with one label, no
delugemu); the rig lock's busy code (tools/rig_lock.py) when another run holds the rig.
"""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path

from ui_flows import REPO
from ui_flows import compare as cmp
from ui_flows.backends import device, emu, host
from ui_flows.flow import unique_scripts

BACKENDS = ("host", "emu", "device")
EXIT_USAGE = 3
# Legs at once when -j is not given: delugemu instances are far heavier than host app processes.
JOBS = {"host": 8, "emu": 4, "device": 1}


class Parser(argparse.ArgumentParser):
    """An argument parser whose usage errors exit EXIT_USAGE, apart from a failed leg's 2."""

    def error(self, message: str):
        self.print_usage(sys.stderr)
        self.exit(EXIT_USAGE, f"{self.prog}: error: {message}\n")


def parser() -> argparse.ArgumentParser:
    ap = Parser(prog="ui_flows.py", description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="command", required=True)

    def common(p: argparse.ArgumentParser) -> None:
        p.add_argument(
            "--out",
            type=Path,
            required=True,
            help="where the run or the comparison goes",
        )
        p.add_argument(
            "-j",
            type=int,
            help="legs run at once (default: 8 on the host, 4 in the emulator)",
        )
        p.add_argument(
            "--store",
            type=Path,
            default=REPO / ".superpowers",
            help="the card cache, base worktrees and base binaries",
        )
        p.add_argument(
            "--flash",
            type=Path,
            help="the emulator's starting settings flash (default: erased; compared with the device, the rig's)",
        )
        p.add_argument(
            "--delugemu",
            type=Path,
            default=emu.DELUGEMU,
            help="delugemu's checkout (default: $DELUGEMU_ROOT, else %(default)s)",
        )
        p.add_argument(
            "--host",
            default=os.environ.get("DELUGE_PROBE_HOST"),
            help="the rig's probe host (ssh destination; default: $DELUGE_PROBE_HOST)",
        )
        p.add_argument(
            "--midi-port",
            default=os.environ.get("DELUGE_MIDI_PORT"),
            help="the probe host's ALSA port for the Deluge (amidi -l), for flows' MIDI steps",
        )
        p.add_argument(
            "--wait",
            action="store_true",
            help="wait for the rig when another run holds it",
        )
        p.add_argument(
            "--audio-wav",
            action="store_true",
            help="emulator: write each leg's audio to raw.s32 (bit-exact) and audio.wav in its artifacts",
        )
        p.add_argument(
            "--save-card",
            type=Path,
            help="emulator: run each leg on its own copy of its card, kept here as <leg>.img (<side>/<leg>.img in a comparison)",
        )
        p.add_argument("flows", nargs="*", type=Path)

    run = sub.add_parser("run", help="play flows on one backend")
    run.add_argument("--backend", choices=BACKENDS, required=True)
    run.add_argument("--build", type=Path, required=True)
    common(run)

    compare = sub.add_parser(
        "compare", help="compare two runs, or make them and compare them"
    )
    compare.add_argument("--a", help="a run's directory, or with --backend a build")
    compare.add_argument("--b", help="a run's directory, or with --backend a build")
    compare.add_argument(
        "--backend",
        choices=BACKENDS,
        help="run --a and --b, two builds, on this backend",
    )
    compare.add_argument(
        "--a-backend",
        choices=("emu", "device"),
        help="run --build on this backend as a",
    )
    compare.add_argument(
        "--b-backend",
        choices=("emu", "device"),
        help="run --build on this backend as b",
    )
    compare.add_argument(
        "--build", type=Path, help="the firmware ELF both backends run"
    )
    common(compare)

    worktree = sub.add_parser(
        "worktree", help="build golden_vt_render at a revision and print its path"
    )
    worktree.add_argument("rev")
    worktree.add_argument("-j", type=int, default=8, help="build jobs")
    worktree.add_argument("--store", type=Path, default=REPO / ".superpowers")
    return ap


def run_backend(
    backend: str,
    build: Path,
    out: Path,
    a: argparse.Namespace,
    *,
    side: str | None = None,
    flash: Path | None = None,
    din_out: bool = True,
    settings: bool = False,
    first_only: bool = False,
) -> int:
    """Plays @a's flows on @backend into @out, as comparison @side when there is one; the number of failed legs. The
    emulator starts from @flash (else @a.flash), compares DIN MIDI only with @din_out and with @first_only runs each
    flow on its first card alone; the device keeps its settings flash with @settings."""
    scripts = unique_scripts(a.flows)
    jobs = a.j or JOBS[backend]
    if backend == "host":
        return host.run(build, scripts, out, jobs, a.store.resolve())
    if backend == "emu":
        save_card = a.save_card.resolve() if a.save_card else None
        return emu.run(
            build,
            scripts,
            out,
            jobs,
            flash=flash or a.flash,
            din_out=din_out,
            audio_wav=a.audio_wav,
            save_card=save_card / side if save_card and side else save_card,
            first_only=first_only,
            delugemu=a.delugemu,
        )
    if not a.host:
        raise SystemExit("the device backend needs --host or $DELUGE_PROBE_HOST")
    return device.run(
        build,
        scripts,
        out,
        host=a.host,
        midi_port=a.midi_port,
        settings=settings,
        wait=a.wait,
    )


def main(argv: list[str] | None = None) -> int:
    try:
        return _main(argv)
    except (device.rig_lock.RigBusy, device.rig_lock.RigLockError) as exc:
        print(f"rig: {exc}", file=sys.stderr)
        return device.rig_lock.EXIT_BUSY
    except (ValueError, OSError, ImportError) as exc:
        print(f"ui_flows: {type(exc).__name__}: {exc}", file=sys.stderr)
        return EXIT_USAGE


def _main(argv: list[str] | None) -> int:
    ap = parser()
    a = ap.parse_args(argv)
    store = a.store.resolve()
    if a.command == "worktree":
        print(host.build_worktree(a.rev, a.j or JOBS["host"], store))
        return 0
    if a.command == "run":
        if not a.flows:
            ap.error("run needs at least one flow")
        return 2 if run_backend(a.backend, a.build, a.out, a) else 0

    out = a.out.resolve()
    if a.a_backend or a.b_backend:
        if (
            not (a.a_backend and a.b_backend and a.build and a.flows)
            or a.a
            or a.b
            or a.backend
        ):
            ap.error(
                "--a-backend and --b-backend take --build and flows, not --a, --b or --backend"
            )
        # Against the device, the emulator runs each flow on the card the rig holds (its header's first), starts from
        # the rig's settings unless --flash names others, and leaves DIN MIDI out: the rig's MIDI is USB.
        with_device = (
            "device" in (a.a_backend, a.b_backend) and a.a_backend != a.b_backend
        )
        failed = 0
        for side, backend in sorted(
            (("a", a.a_backend), ("b", a.b_backend)), key=lambda s: s[1] != "device"
        ):
            other = out / ("b" if side == "a" else "a")
            rig_flash = with_device and backend == "emu" and not a.flash
            failed += run_backend(
                backend,
                a.build,
                out / side,
                a,
                side=side,
                flash=other / ".work" / "flash.bin" if rig_flash else None,
                din_out=not with_device,
                settings=with_device and not a.flash,
                first_only=with_device,
            )
        runs = (out / "a", out / "b")
    elif a.backend:
        if not (a.a and a.b and a.flows):
            ap.error("--backend takes two builds, --a and --b, and flows")
        failed = run_backend(a.backend, Path(a.a), out / "a", a, side="a")
        failed += run_backend(a.backend, Path(a.b), out / "b", a, side="b")
        runs = (out / "a", out / "b")
    else:
        if not (a.a and a.b) or a.flows:
            ap.error(
                "comparing two runs takes --a and --b, their directories, and no flows"
            )
        failed, runs = 0, (Path(a.a), Path(a.b))
    differ, failed_legs = cmp.compare_runs(*runs, out)
    if failed or failed_legs:
        return 2
    return 1 if differ else 0
