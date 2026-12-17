# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""misc-include-cleaner on one file under one build config, read from its exported fixes.

The engine's own fixes carry the edits: an unused include is a replacement deleting its whole line, a missing one an
empty-length replacement inserting `#include <header>` where the engine chose. Offsets are bytes into the file as it
stands.
"""

from __future__ import annotations

import functools
import json
import os
import re
import shlex
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path

import yaml
from includes_scope import for_language, is_header
from tidy_scope import compile_args, parse_findings, tidy_binary

CHECKS = "-*,misc-include-cleaner"
INSERTED = re.compile(r'^#include ([<"][^>"]+[>"])\n?$')


@dataclass(frozen=True)
class Removal:
    """An unused include: its line's text without the newline, and the bytes the engine deletes."""

    line: str
    offset: int
    length: int


@dataclass(frozen=True)
class Insertion:
    """A missing include, spelled with its delimiters (`"x.h"`, `<vector>`), and where the engine inserts it."""

    header: str
    offset: int


@dataclass(frozen=True)
class Judgement:
    """One config's verdict on one file. Compiler errors mean the file was not judged."""

    removals: tuple[Removal, ...]
    insertions: tuple[Insertion, ...]
    errors: tuple[str, ...]


def command(
    binary: str,
    repo: Path,
    rel_path: str,
    flags: list[str],
    ignore_headers: tuple[str, ...],
    fixes: Path,
    language: str,
) -> list[str]:
    """The clang-tidy command judging @p rel_path: the include check alone, its own configuration (so no .clang-tidy
    applies), the ignore list, and no error limit."""
    absolute = str(repo / rel_path)
    options = {
        "CheckOptions": {"misc-include-cleaner.IgnoreHeaders": ";".join(ignore_headers)}
    }
    cmd = [
        binary,
        "--quiet",
        f"--checks={CHECKS}",
        f"--config={json.dumps(options)}",
        f"--header-filter=^{re.escape(absolute)}$",
        "--extra-arg=-ferror-limit=0",
        f"--export-fixes={fixes}",
        absolute,
        "--",
    ]
    if is_header(rel_path):
        cmd += ["-x", f"{language}-header"]
    return cmd + flags


def parse(
    fixes_yaml: str, output: str, repo: Path, rel_path: str, text: bytes
) -> Judgement:
    """The judgement in @p fixes_yaml (the exported fixes) and @p output (the diagnostics) for @p rel_path, whose
    bytes are @p text."""
    target = os.path.realpath(repo / rel_path)
    data = yaml.safe_load(fixes_yaml) if fixes_yaml.strip() else None
    removals: dict[str, Removal] = {}
    insertions: dict[str, Insertion] = {}
    for diagnostic in (data or {}).get("Diagnostics") or []:
        if diagnostic.get("DiagnosticName") != "misc-include-cleaner":
            continue
        for r in diagnostic["DiagnosticMessage"].get("Replacements") or []:
            if os.path.realpath(r["FilePath"]) != target:
                continue
            offset, length, new = r["Offset"], r["Length"], r["ReplacementText"]
            if length > 0 and new == "":
                line = text[offset : offset + length].decode().rstrip("\n")
                removals.setdefault(line, Removal(line, offset, length))
            elif length == 0 and (match := INSERTED.match(new)):
                insertions.setdefault(match.group(1), Insertion(match.group(1), offset))
    _, errors = parse_findings(output, repo, rel_path)
    return Judgement(
        tuple(sorted(removals.values(), key=lambda r: r.offset)),
        tuple(sorted(insertions.values(), key=lambda i: (i.offset, i.header))),
        tuple(errors),
    )


def judge(
    repo: Path,
    rel_path: str,
    entry: dict,
    ignore_headers: tuple[str, ...],
    language: str,
) -> Judgement:
    """misc-include-cleaner's judgement of @p rel_path compiled with @p entry's flags, as @p language ("c" or
    "c++")."""
    with tempfile.TemporaryDirectory() as scratch:
        fixes = Path(scratch) / "fixes.yaml"
        result = subprocess.run(
            command(
                tidy_binary(),
                repo,
                rel_path,
                for_language(compile_args(entry), language),
                ignore_headers,
                fixes,
                language,
            ),
            cwd=entry["directory"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
        exported = fixes.read_text() if fixes.exists() else ""
    return parse(
        exported,
        result.stdout + result.stderr,
        repo,
        rel_path,
        (repo / rel_path).read_bytes(),
    )


def _compiler(entry: dict) -> str:
    args = entry.get("arguments") or shlex.split(entry["command"])
    return args[0]


@functools.cache
def _resolves(
    compiler: str,
    directory: str,
    flags: tuple[str, ...],
    quote_dir: str,
    header: str,
    language: str,
) -> bool:
    result = subprocess.run(
        [
            compiler,
            *flags,
            "-E",
            "-x",
            language,
            "-o",
            os.devnull,
            "-iquote",
            quote_dir,
            "-",
        ],
        input=f"#include {header}\n",
        cwd=directory,
        capture_output=True,
        text=True,
        check=False,
    )
    return result.returncode == 0


def resolves(entry: dict, including: Path, header: str, language: str) -> bool:
    """Whether `#include header`, written in @p including, preprocesses under @p entry's flags as @p language."""
    return _resolves(
        _compiler(entry),
        entry["directory"],
        tuple(for_language(compile_args(entry), language)),
        str(including.parent),
        header,
        language,
    )


# A definition with no declaration before it: the header that declares it (giving it C linkage, say) was removed.
# (clang's -Wmissing-prototypes covers C++ as well as C).
DECLARATION_NEEDED = "-Werror=missing-prototypes"

# Flags that would write a dependency file beside the build's own.
DEPENDENCY_FLAGS = frozenset({"-MD", "-MMD"})


def syntax_errors(
    repo: Path, rel_path: str, entry: dict, language: str, text: bytes
) -> tuple[str, ...]:
    """The errors of @p text compiled, syntax only, as @p rel_path under @p entry's flags (a header standalone), with a
    definition that no declaration precedes counted as one."""
    flags = [
        f
        for f in for_language(compile_args(entry), language)
        if f not in DEPENDENCY_FLAGS
    ]
    kind = f"{language}-header" if is_header(rel_path) else language
    result = subprocess.run(
        [
            _compiler(entry),
            *flags,
            "-fsyntax-only",
            # Every error: a new one must not fall past the limit behind errors the original already had.
            "-ferror-limit=0",
            DECLARATION_NEEDED,
            "-x",
            kind,
            "-iquote",
            str((repo / rel_path).parent),
            "-",
        ],
        input=text,
        cwd=entry["directory"],
        capture_output=True,
        check=False,
    )
    return tuple(
        line
        for line in result.stderr.decode(errors="replace").splitlines()
        if ": error: " in line or ": fatal error: " in line
    )
