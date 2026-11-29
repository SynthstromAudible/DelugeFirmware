"""The arrangement-take-undo-mid gate: a take undone while it still records into the arrangement.

`render_song` plays the generated song RS_ARRANGE_TAKE_AUTOMATED recording the session into the arrangement from the
start (RENDER_ARRANGE_RECORD=1), toggling session clips (RENDER_LAUNCH), and at a set block presses undo as the undo
button does (RENDER_UNDO_MID_TAKE: ActionLogger::undo stops the take, then reverts its step). The scenario prints,
before the take and right after the undo:
    RS-TAKE-BEFORE / RS-TAKE-MIDUNDONE                    every output's arrangement instances
    RS-TAKE-ARRANGED-BEFORE / RS-TAKE-ARRANGED-MIDUNDONE  the arrangement-only clips
    RS-SONGLANE-BEFORE / RS-SONGLANE-MIDUNDONE            the song's own lanes

Gate arrangement-take-undo-mid:
    undoing a take while it records must leave the arrangement as it was before the take: the same instances, no
    arrangement-only clip the take made, and the song's own lanes the take trimmed back
"""

import importlib.util
from pathlib import Path


def _load_sibling(name: str):
    spec = importlib.util.spec_from_file_location(
        name, Path(__file__).with_name(f"{name}.py")
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


render_song = _load_sibling("render_song")

SONG = "RS_ARRANGE_TAKE_AUTOMATED"


def _bodies(result, prefix: str) -> list[str]:
    return [line.split(" ", 1)[1] for line in result.starting(prefix + " ")]


def run(gate):
    env = render_song._generate(gate, SONG)
    if env is None:
        return
    result = gate.run(env=env)
    if not gate.require_standard(result):
        return
    gate.show(result)
    undo = result.starting("RS-TAKE-MIDUNDO ")
    if not undo or "was_recording=1" not in undo[0]:
        gate.fail(
            "RS-TAKE-MIDUNDO — the undo did not land while the take was recording"
        )
        return
    if "recording=0" not in undo[0]:
        gate.fail("RS-TAKE-MIDUNDO — the take was still recording after the undo")
    if not result.starting("RS-LAUNCH "):
        gate.fail(
            "RS-LAUNCH — no clip was toggled before the undo: the take made no instance of its own"
        )
    for before, after, what in (
        ("RS-TAKE-BEFORE", "RS-TAKE-MIDUNDONE", "the arrangement's instances"),
        (
            "RS-TAKE-ARRANGED-BEFORE",
            "RS-TAKE-ARRANGED-MIDUNDONE",
            "the arrangement-only clips",
        ),
        ("RS-SONGLANE-BEFORE", "RS-SONGLANE-MIDUNDONE", "the song's own lanes"),
    ):
        if not _bodies(result, before):
            gate.fail(f"{before} — not printed: the comparison would hold vacuously")
        elif _bodies(result, after) != _bodies(result, before):
            gate.fail(
                f"{after} — undoing the take mid-take did not put back {what} as before the take"
            )
