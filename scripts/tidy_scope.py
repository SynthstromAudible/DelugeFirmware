# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The clang-tidy gates' shared runner: which files they judge, the flags each compiles with, and what they read out
of clang-tidy's output.

The scope is every C or C++ file under a src/ directory scripts/layers.toml lists, except the legacy tree: the
libraries that hold themselves to the house style. check_tidy.py runs general lint over their changed lines;
check_shape.py counts the principle-3 checks (SHAPE_CHECKS) over whole files.
"""

from __future__ import annotations

import json
import os
import re
import shlex
import subprocess
from dataclasses import dataclass
from pathlib import Path

import check_layers

TIDY_VERSION = "23.1.4"

# The checks principle 3 names that a tool can see: the house names, no C arrays, no mutable globals, no macros, no
# unscoped enums. check_shape.py counts them; check_tidy.py leaves them to it.
SHAPE_CHECKS: tuple[str, ...] = (
    "readability-identifier-naming",
    "modernize-avoid-c-arrays",
    "cppcoreguidelines-avoid-non-const-global-variables",
    "cppcoreguidelines-macro-usage",
    "cppcoreguidelines-use-enum-class",
)

SOURCE_SUFFIXES = frozenset({".c", ".cc", ".cpp", ".cxx"})
HEADER_SUFFIXES = frozenset({".h", ".hh", ".hpp"})
# Vendor and build output, and a crate's C ABI header directory (include/, rule 8): C, not the C++ house style.
SKIPPED_SEGMENTS = frozenset({"target", "build", "third_party", "include"})
# The platform directory holds the device crate and the host BSP's shims of system headers, not a C++ library.
SKIPPED_DIRECTORIES = frozenset({"platform"})

# Flags the device database carries that clang's front end does not accept.
DROPPED_FLAGS = frozenset(
    {"-mthumb-interwork", "-fdevirtualize-at-ltrans", "-fuse-linker-plugin"}
)
# Flags whose value follows them, dropped with it.
DROPPED_WITH_VALUE = frozenset({"-o", "-MF", "-MT", "-MQ"})

DIAGNOSTIC = re.compile(
    r"^(?P<path>[^:]+):(?P<line>\d+):\d+: (?P<level>warning|error): (?P<message>.*?)(?: \[(?P<check>[\w.,-]+)\])?$"
)


@dataclass(frozen=True)
class Finding:
    file: str
    line: int
    check: str
    message: str


def in_scope(config: check_layers.Config, rel_path: str) -> bool:
    """Whether @p rel_path is a C or C++ file of a src/ directory the table lists, outside the legacy tree."""
    path = Path(rel_path)
    parts = path.parts
    if len(parts) < 3 or parts[0] != "src":
        return False
    if path.suffix not in SOURCE_SUFFIXES | HEADER_SUFFIXES:
        return False
    if rel_path.startswith(config.tree.legacy.rstrip("/") + "/"):
        return False
    if parts[1] not in config.tree.directories or parts[1] in SKIPPED_DIRECTORIES:
        return False
    return not SKIPPED_SEGMENTS.intersection(parts[2:-1])


def scope_files(config: check_layers.Config, repo: Path) -> list[str]:
    """Every file in scope, repo-relative and sorted."""
    src = repo / "src"
    if not src.is_dir():
        return []
    files = (p.relative_to(repo).as_posix() for p in src.rglob("*") if p.is_file())
    return sorted(f for f in files if in_scope(config, f))


def flags_for(
    database: list[dict], config: check_layers.Config, rel_path: str
) -> tuple[str, list[str]]:
    """The directory and arguments to compile @p rel_path with, minus the input and output.

    The libraries are unity-built, so their own files are not database entries: a file takes an entry naming its
    library's root in the same language (a C file a C entry, anything else a C++ one), else the app's (an entry under
    the legacy tree), whose include path sees every library.
    """
    library = check_layers.owner(config, rel_path)
    is_c = Path(rel_path).suffix == ".c"
    entry = None
    if library is not None:
        fragment = "/" + library.root.removeprefix("src/").rstrip("/") + "/"
        entry = next(
            (
                e
                for e in database
                if (fragment in e["file"] or fragment in e.get("output", ""))
                and (Path(e["file"]).suffix == ".c") == is_c
            ),
            None,
        )
    if entry is None:
        legacy = "/" + config.tree.legacy.rstrip("/") + "/"
        entry = next((e for e in database if legacy in e["file"]), None)
    if entry is None:
        entry = database[0]
    args = entry.get("arguments") or shlex.split(entry["command"])
    kept, skip = [], False
    for arg in args[1:]:
        if skip:
            skip = False
            continue
        if arg in DROPPED_WITH_VALUE:
            skip = True
            continue
        if (
            arg == "-c"
            or arg in DROPPED_FLAGS
            or arg == entry["file"]
            or Path(arg).suffix in SOURCE_SUFFIXES
        ):
            continue
        kept.append(arg)
    return entry["directory"], kept


def tidy_binary() -> str:
    return os.environ.get("CLANG_TIDY", "clang-tidy")


def tidy_version(binary: str) -> str:
    try:
        out = subprocess.run(
            [binary, "--version"], capture_output=True, text=True, check=True
        ).stdout
    except (OSError, subprocess.CalledProcessError):
        return ""
    match = re.search(r"version (\d+\.\d+\.\d+)", out)
    return match.group(1) if match else ""


def run_tidy(
    repo: Path,
    rel_path: str,
    directory: str,
    flags: list[str],
    checks: str | None,
    line_ranges: list[list[int]] | None = None,
) -> str:
    """clang-tidy's output for @p rel_path, its diagnostics limited to that file, with @p checks if given."""
    absolute = str(repo / rel_path)
    command = [tidy_binary(), "--quiet", f"--header-filter=^{re.escape(absolute)}$"]
    if checks is not None:
        command.append(f"--checks={checks}")
    if line_ranges is not None:
        command.append(
            "--line-filter=" + json.dumps([{"name": absolute, "lines": line_ranges}])
        )
    command += [absolute, "--"]
    if Path(rel_path).suffix in HEADER_SUFFIXES:
        command += ["-x", "c++-header"]
    command += flags
    result = subprocess.run(
        command, cwd=directory, capture_output=True, text=True, check=False
    )
    return result.stdout + result.stderr


def parse_findings(
    output: str, repo: Path, rel_path: str
) -> tuple[list[Finding], list[str]]:
    """The findings clang-tidy reported in @p rel_path, and every compiler error it reported anywhere.

    A compiler error means the file was not judged, so its absence of findings proves nothing.
    """
    target = os.path.realpath(repo / rel_path)
    findings: list[Finding] = []
    errors: list[str] = []
    for line in output.splitlines():
        match = DIAGNOSTIC.match(line)
        if not match:
            continue
        check = match.group("check")
        if match.group("level") == "error" and (
            check is None or check == "clang-diagnostic-error"
        ):
            errors.append(line)
            continue
        if check is None or os.path.realpath(match.group("path")) != target:
            continue
        findings.append(
            Finding(rel_path, int(match.group("line")), check, match.group("message"))
        )
    return findings, errors
