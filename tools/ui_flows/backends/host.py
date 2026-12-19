"""The host backend: play flows on the x86 host app, `golden_vt_render` run with its `ui_script` scenario.

The host app runs on a virtual clock, so two runs of one binary are byte-identical, and any snapshot two binaries
disagree on is a difference in behaviour. Each flow (format in tests/harness/README.md) is translated into the host's
UI script:
  - every time is shifted by BOOT_MS, so "ms after boot settles" lands after the host app's boot;
  - a `quit` is put after the last step when the flow has none;
  - `load NAME` is expanded into the Load / pad-keyboard / Select presses every backend makes;
  - `random_colour X Y` is dropped and that pad reads lit or unlit only (1 1 1) in every .state;
  - an encoder turn of more than MAX_DETENTS detents is split into turns the runner takes;
  - every MIDI input step (`midi`, `note`, `noteoff`, `cc`, `pc`, `bend`) becomes `midi HEX`;
  - the steps that are not panel input (`board`, `released`, `model`, `notice`) are dropped.
Each flow is first checked (`check_steps`: no unknown command, no snapshot name twice). A flow that fails the check or
cannot be translated, a card that cannot be extracted and a flow that names no card are reported before anything runs,
and each of their legs fails.

Each flow runs once per card its `# card:` header names. A FAT image (`*.img`) is extracted once with mtools into the
store's card cache, keyed by the image's mtime; a card manifest (`*.card`) is built from this checkout into the run's
work directory, so a kept base binary, whose own source tree may be gone, takes the same card; a directory card is used
as it stands.

Each run's virtual budget is its last step plus BUDGET_MARGIN_MS. Its wall-clock deadline is DEADLINE_FLOOR_S plus
DEADLINE_FACTOR times that budget in seconds: the host app runs faster than real time when the machine is idle, and the
factor keeps a long flow inside its deadline when many legs and other builds share the machine. The app checks that
deadline only while it plays the flow, so a run still going TIMEOUT_GRACE_S past it is killed: a wedged boot or
dispatch is a failed leg, `error: timeout`, not a hung run.
"""

from __future__ import annotations

import concurrent.futures
import dataclasses
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

from ui_flows import REPO, cards
from ui_flows.flow import NOT_INPUT, check_steps, midi_bytes, parse_script

# The host app's boot, in virtual ms: a flow's times count from the moment the panel settles after boot.
BOOT_MS = 5000
# The host runner keeps an encoder's edges in an int8 accumulator, so one step turns at most this many detents.
MAX_DETENTS = 31
# Between the pieces of a split encoder turn.
SPLIT_GAP_MS = 10
# After the last step, before the appended `quit`.
QUIT_GAP_MS = 100
# `load NAME`, as every backend presses it: Load, the browser's listing, one key per character, then Select.
LOAD_OPEN_MS = 1500
LOAD_KEY_MS = 150
LOAD_KEY_HOLD_MS = 40
LOAD_SETTLE_MS = 800
BUTTON_HOLD_MS = 20
# Virtual time the app may run past the last step.
BUDGET_MARGIN_MS = 30_000
# The wall-clock deadline: this many seconds, plus DEADLINE_FACTOR wall seconds for each virtual second of budget.
DEADLINE_FLOOR_S = 120
DEADLINE_FACTOR = 2
# How long past its own deadline a run may go before it is killed.
TIMEOUT_GRACE_S = 60

# A run's translated scripts, logs and built cards, beside its leg directories.
WORK = ".work"

MIDI_STEPS = {"midi", "note", "noteoff", "cc", "pc", "bend"}
# The browser's pad keyboard: (row, keys from column 3).
QWERTY_ROWS = (
    (5, "1234567890-"),
    (4, "QWERTYUIOP"),
    (3, "ASDFGHJKL\0'"),
    (2, "ZXCVBNM,."),
)
KEYS = {" ": (5, 1)}
for _y, _row in QWERTY_ROWS:
    for _x, _ch in enumerate(_row):
        if _ch != "\0":
            KEYS[_ch] = (3 + _x, _y)

PAD_LINE = re.compile(r"^pad (\d+) (\d+) (\d+) (\d+) (\d+)$")


def translate(script: Path) -> tuple[str, set[tuple[int, int]], int]:
    """The host UI script for the flow @script, the pads its `random_colour` steps mask, and the time of
    its last step before the appended `quit`."""
    steps = parse_script(script)
    check_steps(script, steps)
    lines: list[str] = []
    masked: set[tuple[int, int]] = set()
    last = 0
    for at, cmd, args in steps:
        t = at + BOOT_MS
        if cmd in NOT_INPUT:
            continue
        if cmd in MIDI_STEPS:
            lines.append(f"{t} midi {midi_bytes(cmd, args).hex()}")
            last = max(last, t)
            continue
        if cmd == "random_colour":
            masked.add((int(args[0]), int(args[1])))
            continue
        if cmd == "load":
            name = " ".join(args)
            lines += [f"{t} button Load down", f"{t + BUTTON_HOLD_MS} button Load up"]
            k = t + LOAD_OPEN_MS
            for ch in name:
                if ch.upper() not in KEYS:
                    raise ValueError(
                        f"{script.name}: `load` cannot type {ch!r} on the pad keyboard"
                    )
                x, y = KEYS[ch.upper()]
                lines += [
                    f"{k} pad {x} {y} down",
                    f"{k + LOAD_KEY_HOLD_MS} pad {x} {y} up",
                ]
                k += LOAD_KEY_MS
            k += LOAD_SETTLE_MS
            lines += [
                f"{k} button SelectEnc down",
                f"{k + BUTTON_HOLD_MS} button SelectEnc up",
            ]
            last = max(last, k + BUTTON_HOLD_MS)
            continue
        if cmd == "encoder" and abs(int(args[1])) > MAX_DETENTS:
            n, sign, k = abs(int(args[1])), 1 if int(args[1]) > 0 else -1, t
            while n:
                c = min(n, MAX_DETENTS)
                lines.append(f"{k} encoder {args[0]} {sign * c:+d}")
                n -= c
                k += SPLIT_GAP_MS
            last = max(last, k)
            continue
        lines.append(f"{t} {cmd} {' '.join(args)}".rstrip())
        last = max(last, t)
        if cmd == "quit":
            break
    else:
        lines.append(f"{last + QUIT_GAP_MS} quit")
    # A load expansion may run past the next step's time, and the parser needs non-decreasing times.
    timed = sorted((int(line.split()[0]), i, line) for i, line in enumerate(lines))
    return "\n".join(line for _, _, line in timed) + "\n", masked, last


def cache_dir_for(image: Path, cache: Path) -> Path:
    """The extracted tree of @image in @cache: named by the image's stem and its mtime, so an image rewritten since its
    extraction is extracted again."""
    return cache / f"{image.stem}@{image.stat().st_mtime_ns}"


def card_tree(card: str, cache: Path, built: Path) -> Path:
    """The directory tree the host app takes for @card: a directory card as it is, a card manifest built into @built
    from this checkout, a FAT image extracted once into @cache. A binary resolves a manifest against the tree it was
    built in, which a kept base binary no longer has, so both sides are handed the one tree built here."""
    path = cards.resolve(card, REPO)
    if path.suffix == ".card":
        return cards.tree(path, built / cards.label(card))
    if path.suffix != ".img":
        return path
    dest = cache_dir_for(path, cache)
    if not (dest / ".extracted").exists():
        for stale in cache.glob(f"{path.stem}@*"):
            shutil.rmtree(stale)
        dest.mkdir(parents=True)
        subprocess.run(
            ["mcopy", "-s", "-n", "-p", "-m", "-i", str(path), "::/*", str(dest)],
            check=True,
        )
        (dest / ".extracted").write_text(str(path))
    return dest


def mask_state(snapshots: Path, masked: set[tuple[int, int]]) -> None:
    """Rewrite each masked pad's colour in every .state under @snapshots as 1 1 1, so a random colour compares as lit,
    as the emulator backend reads it."""
    if not masked:
        return
    for f in snapshots.glob("*.state"):
        out = []
        for line in f.read_text().splitlines():
            m = PAD_LINE.match(line)
            if m and (int(m[1]), int(m[2])) in masked:
                line = f"pad {m[1]} {m[2]} 1 1 1"
            out.append(line)
        f.write_text("\n".join(out) + "\n")


def leg_name(script: Path, card: str) -> str:
    return f"{script.stem}@{cards.label(card)}"


def deadline_s(last_ms: int) -> int:
    """The wall-clock seconds a run whose last step is at @last_ms may take."""
    return DEADLINE_FLOOR_S + DEADLINE_FACTOR * (last_ms + BUDGET_MARGIN_MS) // 1000


def kill_after_s(last_ms: int) -> int:
    """The wall-clock seconds after which a run whose last step is at @last_ms is killed: past its own deadline, so
    the app's own check reports first whenever it can."""
    return deadline_s(last_ms) + TIMEOUT_GRACE_S


def text_of(out: str | bytes | None) -> str:
    """A killed run's captured output, which arrives undecoded."""
    if isinstance(out, bytes):
        return out.decode(errors="replace")
    return out or ""


@dataclasses.dataclass
class Leg:
    """One script on one card, translated and with its card's tree, or the reason it cannot run."""

    name: str
    text: str = ""
    masked: set[tuple[int, int]] = dataclasses.field(default_factory=set)
    last: int = 0
    tree: Path | None = None
    error: str | None = None


def why(e: BaseException) -> str:
    return f"{type(e).__name__}: {e}"


def prepare(scripts: list[Path], cache: Path, built: Path) -> list[Leg]:
    """Every script's legs, each translated and given its card's tree once, before anything runs. A failure is the
    leg's error, printed now, so one bad script or card fails its own legs and not the run."""
    trees: dict[str, Path | str] = {}
    legs = []
    for script in scripts:
        named = cards.cards(script)
        if not named:
            legs.append(
                Leg(f"{script.stem}@nocard", error="no `# card:` header names a card")
            )
            print(
                f"UI-FLOWS-ERROR {script.name}: no `# card:` header names a card",
                flush=True,
            )
            continue
        try:
            text, masked, last = translate(script)
        except Exception as e:  # noqa: BLE001 - any failure is this script's, reported as its legs'
            text, masked, last, bad = "", set(), 0, why(e)
            print(f"UI-FLOWS-ERROR {script.name}: {bad}", flush=True)
        else:
            bad = None
        for card in named:
            if card not in trees:
                try:
                    trees[card] = card_tree(card, cache, built)
                except Exception as e:  # noqa: BLE001 - a card that cannot be extracted fails the legs on it
                    trees[card] = why(e)
                    print(f"UI-FLOWS-ERROR card {card}: {trees[card]}", flush=True)
            tree = trees[card]
            error = bad or (f"card {card}: {tree}" if isinstance(tree, str) else None)
            legs.append(
                Leg(
                    leg_name(script, card),
                    text,
                    masked,
                    last,
                    tree if isinstance(tree, Path) else None,
                    error,
                )
            )
    return legs


def run_leg(binary: Path, leg: Leg, out: Path) -> tuple[str, dict]:
    """Run @leg with @binary, writing its snapshots to @out/<leg>/; the leg's name and result. A leg that
    cannot run, or whose run raises, is a failed leg with the reason as its status."""
    if leg.error is not None:
        return leg.name, {"status": f"error: {leg.error}"}
    try:
        return leg.name, run_prepared(binary, leg, out)
    except Exception as e:  # noqa: BLE001 - e.g. a missing binary: this leg failed, the others still run
        return leg.name, {"status": f"error: {why(e)}"}


def run_prepared(binary: Path, leg: Leg, out: Path) -> dict:
    got = out / leg.name
    host = out / WORK / "scripts" / f"{leg.name}.txt"
    host.parent.mkdir(parents=True, exist_ok=True)
    host.write_text(leg.text)
    env = dict(
        os.environ,
        UI_SNAPSHOT_MIDI="1",
        GOLDEN_SCENARIO="ui_script",
        UI_SCRIPT=str(host),
        UI_SNAPSHOT_DIR=str(got),
        UI_CARD=str(leg.tree),
        GOLDEN_VIRTUAL_BUDGET_MS=str(leg.last + BUDGET_MARGIN_MS),
        GOLDEN_SCENARIO_DEADLINE_S=str(deadline_s(leg.last)),
    )
    t0 = time.monotonic()
    try:
        r = subprocess.run(
            [str(binary)],
            cwd=REPO,
            env=env,
            check=False,  # a failed leg is a result, read from its exit code below
            capture_output=True,
            text=True,
            errors="replace",
            timeout=kill_after_s(leg.last),
        )
    except subprocess.TimeoutExpired as e:
        head, stdout, stderr, status = (
            "timeout",
            text_of(e.stdout),
            text_of(e.stderr),
            "error: timeout",
        )
    else:
        ok = r.returncode == 0 and "UI-SCRIPT-RESULT failures=0" in r.stdout
        head, stdout, stderr = f"exit {r.returncode}", r.stdout, r.stderr
        status = "ok" if ok else head
    wall = time.monotonic() - t0
    (out / WORK / "logs").mkdir(parents=True, exist_ok=True)
    (out / WORK / "logs" / f"{leg.name}.log").write_text(
        f"{head}\n--- stdout\n{stdout}\n--- stderr\n{stderr}"
    )
    mask_state(got, leg.masked)
    return {
        "status": status,
        "wall_s": round(wall, 2),
        "snapshots": len(list(got.glob("*.state"))) if got.exists() else 0,
    }


def tree_defines(test_builds) -> list[str]:
    """The CMake defines a base's own @test_builds configures its test trees with: its TEST_TREE_DEFINES, or none for a
    tree that names none."""
    return list(getattr(test_builds, "TEST_TREE_DEFINES", []))


def host_compilers() -> dict[str, str]:
    """CC and CXX for the host-app tree, by this checkout's rule (scripts/tasks/llvm_root.py: DELUGE_LLVM_ROOT's clang
    when that is set): a base's own scripts may predate that rule, and base and head must build with one compiler."""
    import importlib.util

    spec = importlib.util.spec_from_file_location(
        "ui_flows_llvm_root", REPO / "scripts" / "tasks" / "llvm_root.py"
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.host_compilers()


def build_worktree(rev: str, jobs: int, store: Path) -> Path:
    """Build golden_vt_render at @rev in a detached worktree under @store, with the toolchain DBT_TOOLCHAIN_PATH names
    (else this checkout's), and copy it to @store/flows-bin/<sha>/. The worktree's own scripts/tasks/test_builds.py names
    the targets, so a base builds what its own tree builds."""
    sha = subprocess.run(
        ["git", "-C", str(REPO), "rev-parse", "--verify", f"{rev}^{{commit}}"],
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    root = store / "flows-wt" / sha[:12]
    if not root.exists():
        subprocess.run(
            ["git", "-C", str(REPO), "worktree", "add", "--detach", str(root), sha],
            check=True,
        )
    toolchain = (
        Path(os.environ.get("DBT_TOOLCHAIN_PATH", str(REPO))) / "toolchain" / "current"
    )
    env = dict(os.environ)
    env["PATH"] = os.pathsep.join(
        [
            str(toolchain / "cmake" / "bin"),
            str(toolchain / "ninja-build" / "bin"),
            env["PATH"],
        ]
    )
    sys.path.insert(0, str(root / "scripts" / "tasks"))
    import test_builds

    # A base from before the host build moved still has it at sim/.
    host_root = "src/platform/host" if (root / "src/platform/host").is_dir() else "sim"
    tree = root / "build" / "host-app"
    cc = host_compilers()
    configured = tree / "CMakeCache.txt"
    if (
        configured.is_file()
        and f"CMAKE_CXX_COMPILER:FILEPATH={shutil.which(cc['CXX'])}"
        not in configured.read_text(errors="replace")
    ):
        shutil.rmtree(tree)
    if not (tree / "build.ninja").exists():
        subprocess.run(
            [
                "cmake",
                "-S",
                host_root,
                "-B",
                str(tree),
                "-G",
                "Ninja",
                f"-DCMAKE_C_COMPILER={shutil.which(cc['CC'])}",
                f"-DCMAKE_CXX_COMPILER={shutil.which(cc['CXX'])}",
                *tree_defines(test_builds),
            ],
            cwd=root,
            env=env,
            check=True,
        )
    # The app's targets: its tree's link closure, or, in a base from before the closure, the list test_builds kept.
    if hasattr(test_builds, "host_app_targets"):
        targets = test_builds.host_app_targets(tree)
    else:
        targets = test_builds.HOST_APP_TARGETS
    subprocess.run(
        ["ninja", "-j", str(jobs), "-C", str(tree), *targets],
        cwd=root,
        env=env,
        check=True,
    )
    # A base with the root workspace builds golden with `-p` and its harness profile from the root. An older base
    # builds it from its own crate directory with `--release`; this checkout's Cargo.toml excludes `.superpowers`, so
    # cargo takes that crate as its own root instead of walking up into this checkout's workspace. A --store elsewhere
    # inside this checkout would need the same exclude.
    if (root / "Cargo.toml").is_file():
        cwd, argv, profile = (
            root,
            ["cargo", "build", "-p", "golden_vt_render", "--profile", "harness"],
            "harness",
        )
    else:
        golden_dir = (
            "tests/harness/golden_vt_render"
            if (root / "tests/harness/golden_vt_render").is_dir()
            else "src/bsp/rust/harness/golden_vt_render"
        )
        cwd, argv, profile = (
            root / golden_dir,
            ["cargo", "build", "--release"],
            "release",
        )
    subprocess.run(
        [*argv, "--locked"],
        cwd=cwd,
        env=dict(
            env,
            DELUGE_HOSTAPP_BUILD_DIR=str(tree),
            CARGO_TARGET_DIR=str(root / "build" / "cargo-harness"),
            CARGO_BUILD_JOBS=str(jobs),
        ),
        check=True,
    )
    locks = subprocess.run(
        ["git", "-C", str(root), "ls-files", "*Cargo.lock"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.split()
    if locks:
        subprocess.run(["git", "-C", str(root), "checkout", "--", *locks], check=True)
    dest = store / "flows-bin" / sha[:12] / "golden_vt_render"
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(root / "build" / "cargo-harness" / profile / "golden_vt_render", dest)
    return dest


def run(binary: Path, scripts: list[Path], out: Path, jobs: int, store: Path) -> int:
    """Every leg of @scripts on @binary: each leg's snapshots in @out/<leg>/, its translated script, log and card
    tree under @out/.work/, every leg's result in @out/results.json; the number of failed legs. @out's leg
    directories are cleared first, so a reused @out holds only this run's snapshots."""
    cache = store / "flows-cards"
    cache.mkdir(parents=True, exist_ok=True)
    out = out.resolve()
    work = out / WORK
    legs = prepare(scripts, cache, work / "cards")
    t0 = time.monotonic()
    if out.is_dir():
        for d in out.iterdir():
            if d.is_dir() and not d.name.startswith("."):
                shutil.rmtree(d)
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        results = dict(pool.map(lambda leg: run_leg(binary.resolve(), leg, out), legs))
    out.mkdir(parents=True, exist_ok=True)
    (out / "results.json").write_text(
        json.dumps(
            {
                "backend": "host",
                "total_wall_s": round(time.monotonic() - t0, 1),
                "legs": results,
            },
            indent=1,
        )
        + "\n"
    )
    for leg in legs:
        print(f"{leg.name} {results[leg.name]['status']}", flush=True)
    return sum(r["status"] != "ok" for r in results.values())
