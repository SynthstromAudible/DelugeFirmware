"""Arrangement playback reads its instances through the snapshot reader, never Output::clipInstances.

Fails if src/deluge/playback/mode/arrangement.cpp names `clipInstances`, or if one of the render-tier Output functions
that read the arrangement does: they read `deluge::model::instances_of` (model/topology/render_instances.h), which takes
the published snapshot when one is current. It names the render's readers it knows: a new render-tier reader of the
arrangement elsewhere goes on RENDER_FUNCTIONS (or its file beside ARRANGEMENT).

Gate render-instance-reads:
    arrangement playback (playback/mode/arrangement.cpp and the Output functions that end or pick an arrangement clip
    at a position) reads its instances through deluge::model::instances_of, never Output::clipInstances
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ARRANGEMENT = ROOT / "src/deluge/playback/mode/arrangement.cpp"
OUTPUT = ROOT / "src/deluge/model/output.cpp"
RENDER_FUNCTIONS = (
    "Output::pickAnActiveClipForArrangementPos",
    "Output::endAnyArrangementRecording",
    "Output::endArrangementPlayback",
)


def _strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    return re.sub(r"//[^\n]*", "", text)


def _function_body(text: str, name: str) -> str:
    start = text.find(name + "(")
    if start < 0:
        raise SystemExit(f"check_render_instance_reads: no definition of {name}")
    brace = text.index("{", start)
    depth = 0
    for i in range(brace, len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[brace : i + 1]
    raise SystemExit(f"check_render_instance_reads: {name}'s body does not close")


def main() -> int:
    bad = []
    if "clipInstances" in _strip_comments(ARRANGEMENT.read_text()):
        bad.append(str(ARRANGEMENT.relative_to(ROOT)))
    output = _strip_comments(OUTPUT.read_text())
    bad += [
        name
        for name in RENDER_FUNCTIONS
        if "clipInstances" in _function_body(output, name)
    ]
    for where in bad:
        print(
            f"RENDER-INSTANCE-READS {where} reads Output::clipInstances; read deluge::model::instances_of"
        )
    print(f"RENDER-INSTANCE-READS offenders={len(bad)}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
