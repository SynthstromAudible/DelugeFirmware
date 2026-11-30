"""The arrangement's instances live only in the model's records: no file under src/ names an output's instance list.

Fails if a file under src/ names `clipInstances` outside a string (the song file's attribute keeps that name). Every
reader reads `deluge::model::instances_of` (model/topology/render_instances.h): the published instance table, or the
records for a song with no table; every write is an instance Edit or a model write in model/edits/instance_edits.cpp.

Gate render-instance-reads:
    no file under src/ names an output's instance list: the instances are the records', read through the published
    instance table or the records themselves
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ALLOWED: set[str] = set()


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
