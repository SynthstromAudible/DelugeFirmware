"""Every reader of the arrangement's instances reads the published instance table or the records, never an
output's instance list.

Fails if a file under src/ names `clipInstances`, but for the list's own member and type and the instance store's
mirror in model/edits/instance_edits.cpp (all of which go when the lists do). Readers read
`deluge::model::instances_of` (model/topology/render_instances.h): the published instance table, or the records for a
song with no table.

Gate render-instance-reads:
    no file under src/ but the list's own definitions and the instance store reads an output's instance list:
    every reader reads the published instance table or the records
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ALLOWED = {
    "src/deluge/model/edits/instance_edits.cpp",
    "src/deluge/model/output.h",
    "src/deluge/model/clip/clip_instance.h",
    "src/deluge/model/clip/clip_instance.cpp",
    "src/deluge/model/clip/clip_instance_vector.h",
}


def _strip_comments(text: str) -> str:
    text = re.sub(
        r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.DOTALL
    )
    text = re.sub(r'"(?:\\.|[^"\\])*"', '""', text)
    return re.sub(r"//[^\n]*", "", text)


def main() -> int:
    offenders = []
    for path in sorted((ROOT / "src").rglob("*")):
        if path.suffix not in {".cpp", ".h", ".hpp"}:
            continue
        rel = str(path.relative_to(ROOT))
        if rel in ALLOWED:
            continue
        for number, line in enumerate(
            _strip_comments(path.read_text(errors="replace")).splitlines(), 1
        ):
            if "clipInstances" in line:
                offenders.append(f"{rel}:{number}: {line.strip()}")
    for where in offenders:
        print(f"RENDER-INSTANCE-READS {where}")
    print(f"RENDER-INSTANCE-READS offenders={len(offenders)}")
    return 1 if offenders else 0


if __name__ == "__main__":
    sys.exit(main())
