"""Every write to an arrangement instance is an instance Edit or a model write in model/edits/instance_edits.cpp.

Fails if any other file under src/ changes an output's instance list (`clipInstances.insertSorted / insertAt / erase /
clear / swap / reserveExtra`) or assigns an instance's position, length or clip. Those writes go through the Edits or
`deluge::edits::writes`, each in an InstanceOperation, so the published instance table is never stale.

Gate instance-writes:
    no file under src/ but model/edits/instance_edits.cpp writes an arrangement instance: every write is an instance
    Edit or a model write, which republishes the instance table before the render resumes
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ALLOWED = {"src/deluge/model/edits/instance_edits.cpp"}
LIST_WRITE = re.compile(
    r"clipInstances\s*\.\s*(insertSorted|insertAt|erase|clear|swap|reserveExtra)\s*\("
)
FIELD_WRITE = re.compile(
    r"\b\w*[Ii]nstance\w*\s*(?:->|\.)\s*(?:pos|length|clip)\s*(?:=(?!=)|\+=|-=)"
)


def _strip_comments(text: str) -> str:
    text = re.sub(
        r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.DOTALL
    )
    return re.sub(r"//[^\n]*", "", text)


def main() -> int:
    offenders = []
    for path in sorted((ROOT / "src").rglob("*")):
        if path.suffix not in {".cpp", ".h", ".hpp"}:
            continue
        rel = str(path.relative_to(ROOT))
        if rel in ALLOWED:
            continue
        text = _strip_comments(path.read_text(errors="replace"))
        for number, line in enumerate(text.splitlines(), 1):
            if LIST_WRITE.search(line) or (
                "ClipInstance" in text and FIELD_WRITE.search(line)
            ):
                offenders.append(f"{rel}:{number}: {line.strip()}")
    for where in offenders:
        print(f"INSTANCE-WRITES {where}")
    print(f"INSTANCE-WRITES offenders={len(offenders)}")
    return 1 if offenders else 0


if __name__ == "__main__":
    sys.exit(main())
