"""The instrument clip port's own code, for scripts/tasks/source_coverage.sh: what every scene spec reaches of it.

The scope is the files the port added to the scenes, services, host and model, and the quantize gesture it shares
with automation. One pool, `scenes`, plays every spec `ui-scenes-spec` plays, each on its own card as that gate gives
it. A function no spec reaches has no case yet; whether it is dead, or reached only on the device, is read from the
code, not from the count.
"""

import concurrent.futures
import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]

SCOPE: dict[str, tuple[str, ...] | None] = {
    "src/deluge/gui/ui/row_colours.cpp": None,
    "src/deluge/gui/ui/shell_host/audition_voices.cpp": None,
    "src/deluge/gui/ui/shell_host/scale_commands.cpp": None,
    "src/deluge/model/instrument/create_drum.cpp": None,
    "src/ui/scenes/instrument_clip/note_editors.cpp": None,
    "src/ui/scenes/services/auditions.cpp": None,
    "src/ui/scenes/services/clip_composite.cpp": None,
    "src/ui/scenes/services/quantize_gesture.cpp": None,
    "src/ui/views/grid/row_composite.cpp": None,
}
POOLS = ("scenes",)
# Specs at once; each is its own harness process.
SPEC_JOBS = 4


def _load(path: str, name: str):
    spec = importlib.util.spec_from_file_location(name, ROOT / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def run(binary: Path, out: Path) -> int:
    for old in (out / "profraw").rglob("*.profraw"):
        old.unlink()
    sys.path.insert(0, str(ROOT / "scripts/tasks"))
    clip = _load(
        "scripts/tasks/coverage_profiles/instrument_clip.py", "instrument_clip_profile"
    )
    checks = _load("tests/integration/checks/scenes_spec.py", "scenes_spec_check")
    cards = checks._cards(ROOT)
    ids = sorted(checks._spec_files(ROOT))
    with concurrent.futures.ThreadPoolExecutor(SPEC_JOBS) as pool:
        results = list(
            pool.map(
                lambda spec_id: (
                    spec_id,
                    clip._run_spec(
                        binary, out, "scenes", spec_id, cards, checks.FIXTURE_CARD
                    ),
                ),
                ids,
            )
        )
    failed = [name for name, ok in results if not ok]
    with (out / "runs.log").open("w") as log:
        for name, ok in results:
            print(f"{name}: {'PASS' if ok else 'FAIL'}", file=log)
    print(
        f"coverage runs: {len(results) - len(failed)} passed, {len(failed)} failed {failed}"
    )
    return 1 if failed else 0
