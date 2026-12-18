"""The arrangement's instances live only in the model's records: no file under src/ names an output's instance list.

Fails if a file under src/ names `clipInstances` outside a string (the song file's attribute keeps that name), or if a
file but model/edits/instance_edits.cpp (and the refresh's carry-over of a track's records in
model/project_bridge/topology_bridge.cpp) writes a track's instance records (`.instances` assigned, or changed by
push_back / insert / erase / clear / reserve / emplace_back / swap / resize / assign). Every reader reads
`deluge::model::instances_of` (model/topology/render_instances.h): the published instance table, or the records for a
song with no table; every write is an instance Edit or a model write, which republishes the table.

Gate render-instance-reads:
    no file under src/ names an output's instance list, and none but the instance store writes a track's instance
    records: the instances are the records', read through the published instance table or the records themselves
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ALLOWED: set[str] = set()
RECORD_WRITERS = {
    "src/deluge/model/edits/instance_edits.cpp",
    "src/deluge/model/project_bridge/topology_bridge.cpp",
}
RECORD_WRITE = re.compile(
    r"(?:\.|->)instances\s*(?:\.\s*(?:push_back|insert|erase|clear|reserve|emplace_back|swap|resize|assign)\s*\(|=(?!=))"
)


def _strip_comments(text: str) -> str:
    text = re.sub(
        r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.DOTALL
    )
    text = re.sub(r'"(?:\\.|[^"\\])*"', '""', text)
    return re.sub(r"//[^\n]*", "", text)


def main() -> int:
    offenders = []
    for path in sorted((ROOT / "src").rglob("*")):
        if path.suffix not in {".cpp", ".cppm", ".h", ".hpp"}:
            continue
        rel = str(path.relative_to(ROOT))
        if rel in ALLOWED:
            continue
        for number, line in enumerate(
            _strip_comments(path.read_text(errors="replace")).splitlines(), 1
        ):
            if "clipInstances" in line:
                offenders.append(f"{rel}:{number}: {line.strip()}")
            elif rel not in RECORD_WRITERS and RECORD_WRITE.search(line):
                offenders.append(
                    f"{rel}:{number}: writes a track's instance records: {line.strip()}"
                )
    for where in offenders:
        print(f"RENDER-INSTANCE-READS {where}")
    print(f"RENDER-INSTANCE-READS offenders={len(offenders)}")
    return 1 if offenders else 0


if __name__ == "__main__":
    sys.exit(main())
