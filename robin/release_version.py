"""Writes the header with the release version.

Usage: release_version.py <CMakeLists.txt> <template> <header> <none | project> <release type | none>

`project` is the version that the CMakeLists.txt gives its project, and `none` is 0.0.0.
"""

import re
import sys
from pathlib import Path

project, template, header = map(Path, sys.argv[1:4])
which, kind = sys.argv[4:]
major = minor = patch = "0"
if which == "project":
    text = project.read_text(encoding="utf-8")
    found = re.search(
        r"^project\([^)]*\bVERSION\s+(\d+)\.(\d+)\.(\d+)\b", text, re.MULTILINE
    )
    if not found:
        sys.exit(f"{project}: project() has no VERSION with three numbers")
    major, minor, patch = found.groups()
VALUES = {
    "@RELEASE_VERSION_MAJOR@": major,
    "@RELEASE_VERSION_MINOR@": minor,
    "@RELEASE_VERSION_PATCH@": patch,
    "@RELEASE_PRERELEASE@": "" if kind in ("none", "release") else f"-{kind}",
    "@RELEASE_IS_RELEASE@": "true" if kind == "release" else "false",
}

text = template.read_text(encoding="utf-8")
for name, value in VALUES.items():
    text = text.replace(name, value)
header.parent.mkdir(parents=True, exist_ok=True)
header.write_text(text, encoding="utf-8", newline="\n")
