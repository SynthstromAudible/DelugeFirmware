"""The legacy instrument clip view's coverage profile for scripts/tasks/source_coverage.sh, for its port.

The scope is the view and the timeline and clip-view code it reaches. The runs fall in three pools, reported apart:
`oracle`, the runs whose effects a frozen oracle records (the freezer, which writes into a scratch directory under
out-dir, and the differential specs that read the frozen files); `specs`, the other scene specs that drive the legacy
view, which pin it only as far as their own expectations go; and `x86`, the parity scripts the port is compared with
`main` on, played once on the instrumented binary. A function no pool reaches has no case yet; whether it is dead is
read from the code, not from the count.

The x86 pool needs DELUGE_CONTENT_CARDS, as tools/x86_parity.py does, for the scripts' cards.
"""

import concurrent.futures
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts/tasks"))

SCOPE: dict[str, tuple[str, ...] | None] = {
    "src/deluge/gui/views/instrument_clip_view.cpp": None,
    "src/deluge/gui/views/clip_view.cpp": None,
    "src/deluge/gui/views/clip_navigation_timeline_view.cpp": None,
    "src/deluge/gui/views/timeline_view.cpp": None,
    "src/deluge/gui/views/accidental_rows.cpp": None,
    "src/deluge/model/clip/instrument_clip_minder.cpp": None,
    # The port's own code, which the legacy view's members reach as they move off it.
    "src/ui/scenes/services/auditions.cpp": None,
    "src/deluge/gui/ui/shell_host/audition_voices.cpp": None,
}
POOLS = ("oracle", "specs", "x86")
# The scene specs each spec pool runs, by id (their path under tests/integration/ui/scenes without the extension).
SPECS: dict[str, tuple[str, ...]] = {
    "oracle": (
        "freeze/instrument_clip_oracles_spec",
        "instrument_clip_differential_spec",
        "note_edit_differential_spec",
        "clip_note_edits_differential_spec",
    ),
    "specs": (
        "note_edit_seam_spec",
        "note_mode_reads_spec",
        "menu_entry_spec",
        "pad_forward_spec",
        "note_writes_spec",
        "velocity_edits_spec",
        "clip_rows_spec",
        "instrument_clip_scene_spec",
        "automation_differential_spec",
        "audition_hold_spec",
        "keyboard_differential_spec",
        "slicer_scene_spec",
        "kit_row_gestures_spec",
        "drum_creator_port_spec",
        "create_drum_spec",
    ),
}
# The freezer records only with this set; the profile points it at a scratch directory, never at the goldens.
FREEZER_OUT = "INSTRUMENT_CLIP_ORACLE_OUT"
# The parity scripts the port is gated on (tests/ui-scripts/parity/<name>.txt).
X86_SCRIPTS = (
    "p01-views", "p02-encoders-clip", "p04-instrument-buttons", "p05-grid", "p07-shift-shortcuts",
    "p10-load-save", "p13-shortcut-blink", "p14-pad-brightness", "p20-learn", "ac01-accidentals",
    "sm06-play-direction", "sm29-audition-shortcut", "sm31-automation-note-editor", "sm18-automation-kit",
    "k01-keyboard-exits", "s01-session-transitions", "a01-arranger-instances", "n01-note-edit-note",
    "n01-note-edit-row", "n01-note-edit-entry", "n01-note-edit-holds", "ce01-clip-notes", "ce01-clip-params",
    "ce01-clip-rows", "i01-instrument-clip-kit", "i01-instrument-clip-scale", "i01-instrument-clip-nav",
    "ce01-clip-quantize", "ce01-clip-clipboard", "i01-instrument-clip-modes", "i01-instrument-clip-oled",
)  # fmt: skip
SPEC_TIMEOUT_S = 600
# Legs run at once, as tools/x86_parity.py's default.
X86_JOBS = 8


def _load(path: str, name: str):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _profile_file(out: Path, pool: str, run: str) -> str:
    # %c writes as the counters count (the harness ends with a bare exit_group); %8m merges every process into a pool
    # of files, where %p would let a process whose pid was reused overwrite an earlier one's profile.
    return str(out / "profraw" / pool / run / "cov-%c%8m.profraw")


def _run_spec(
    binary: Path, out: Path, pool: str, spec_id: str, cards: dict[str, str], card: str
) -> bool:
    env = dict(
        os.environ,
        GOLDEN_SCENARIO="scenes_spec",
        SCENES_SPEC=spec_id,
        SCENES_SPEC_CARD=cards.get(spec_id, card),
        LLVM_PROFILE_FILE=_profile_file(out, pool, spec_id.replace("/", "_")),
    )
    if spec_id.startswith("freeze/"):
        env[FREEZER_OUT] = str(out / "freezer-scratch")
    log = out / "logs" / f"{spec_id.replace('/', '_')}.log"
    log.parent.mkdir(parents=True, exist_ok=True)
    try:
        r = subprocess.run(
            [str(binary)], cwd=ROOT, env=env, capture_output=True, text=True, errors="replace",
            timeout=SPEC_TIMEOUT_S, check=False,
        )  # fmt: skip
    except subprocess.TimeoutExpired:
        log.write_text("timeout\n")
        return False
    log.write_text(
        f"exit {r.returncode}\n--- stdout\n{r.stdout}\n--- stderr\n{r.stderr}"
    )
    return r.returncode == 0 and "SCENES-SPEC-RESULT failures=0" in r.stdout


def load_x86_parity():
    """tools/x86_parity.py as a module; it imports its siblings in tools/ (ui_script_cards) by bare name."""
    if str(ROOT / "tools") not in sys.path:
        sys.path.insert(0, str(ROOT / "tools"))
    return _load("tools/x86_parity.py", "x86_parity")


def _run_x86(binary: Path, out: Path) -> bool:
    x86 = load_x86_parity()
    scripts = [ROOT / "tests/ui-scripts/parity" / f"{name}.txt" for name in X86_SCRIPTS]
    # The card cache tools/x86_parity.py keeps by default, so an image is extracted once for both.
    cache = ROOT / ".superpowers" / "x86-cards"
    cache.mkdir(parents=True, exist_ok=True)
    legs = x86.prepare(scripts, cache, out / "x86-cards-built")
    # Every leg profiles into one pool; run_prepared hands each run a copy of this environment.
    os.environ["LLVM_PROFILE_FILE"] = _profile_file(out, "x86", "scripts")
    try:
        results = x86.run_side(binary, legs, out / "x86", X86_JOBS)
    finally:
        del os.environ["LLVM_PROFILE_FILE"]
    return all(r["status"] == "ok" for r in results.values())


def run(binary: Path, out: Path) -> int:
    for old in (out / "profraw").rglob("*.profraw"):
        old.unlink()
    checks = _load("tests/integration/checks/scenes_spec.py", "scenes_spec_check")
    cards = checks._cards(ROOT)
    jobs = [(pool, spec_id) for pool, ids in SPECS.items() for spec_id in ids]
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        spec_results = list(
            pool.map(
                lambda job: (
                    job[1],
                    _run_spec(binary, out, job[0], job[1], cards, checks.FIXTURE_CARD),
                ),
                jobs,
            )
        )
    results = spec_results + [("x86 scripts", _run_x86(binary, out))]
    failed = [name for name, ok in results if not ok]
    with (out / "runs.log").open("w") as log:
        for name, ok in results:
            print(f"{name}: {'PASS' if ok else 'FAIL'}", file=log)
    print(
        f"coverage runs: {len(results) - len(failed)} passed, {len(failed)} failed {failed}"
    )
    return 1 if failed else 0
