#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Respell the legacy strings' names (those of src/deluge/gui/l10n, which wave 4 deleted) as ui/l10n's, in the files
and folders given.

The migration's waves 1 and 2 ran it over their directories; a branch that was open meanwhile runs it again after
merging next, which no longer has the legacy names at all: respelled code is left alone. It reads
catalog/legacy_names.json, which is kept for it alone. Run from the repository root:

    scripts/codemods/l10n_respell.py src/ui tests

What it rewrites:
- a legacy id, `deluge::l10n::String::STRING_FOR_ERROR_SD_CARD` or bare `STRING_FOR_ERROR_SD_CARD`, as
  `deluge::ui::l10n::TextId::ErrorSdCard` or `TextId::ErrorSdCard` (the key catalog/legacy_names.json names), comments
  included;
- the type `deluge::l10n::String` as `TextId` and `kNumStrings` as `kTextCount`; in a file with `using …l10n::String;`,
  its bare `String` too, and in the UI's namespace a bare `String::STRING_FOR_…` (the bridge's) as `l10n::TextId::…`;
- the lookups `get`, `getView`, `shortLabel` and `shortForm` as `c_str`, `text`, `label` and `short_text`;
- `#include "gui/l10n/strings.h"` as `import deluge.ui.l10n.id;`, and `#include "gui/l10n/l10n.h"` and
  `#include "gui/l10n/short_label.h"` as `import deluge.ui.l10n;`, the import joining the file's import run (after
  its module declaration, else after its last include), std first and the rest by name;
- an assignment of English to `chosenLanguage` is deleted, with a spec hook that held only it (the locale in use is
  English from the start), and `#include "gui/l10n/language.h"` with it once no code in the file names the
  language.

A qualifier `l10n::` stays relative in a file in `namespace deluge::ui…`, or one that aliases `l10n` as
`deluge::ui::l10n`; elsewhere the name is spelled in full. A bare `String` is respelled only in code, in a file with a
legacy `using …l10n::String;`.

What it leaves alone: quoted text (a string literal, or a quoted span in a comment), a comment on a line that names
origin/main or upstream (it quotes their names), a line holding `l10n-respell: keep`, and a file holding
`l10n-respell: skip-file`. A legacy name the catalog does not know, outside a comment, or one left qualified by a
`String` the file does not declare, is refused: the file is not written, and is named.

What is left to a person: a bare id passed to a macro whose body adds the qualifier comes out qualified twice, a local
helper named like a lookup (`text`, `label`) becomes ambiguous by argument-dependent lookup, and a comment above a
deleted hook stays. Each of the first two fails to compile.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LEGACY_NAMES = ROOT / "src/ui/l10n/catalog/legacy_names.json"
SUFFIXES = {".h", ".hpp", ".c", ".cpp", ".cppm", ".inc"}
UI_QUALIFIER = "deluge::ui::l10n::"

_LEGACY = r"(?:STRING_FOR_\w+|EMPTY_STRING)\b"
_QUALIFIER = r"(?P<q>(?<![\w:])(?:::)?deluge::(?:ui::)?l10n::|(?<![\w:])l10n::)"
_ALIAS = re.compile(r"\bnamespace\s+(?P<name>\w+)\s*=\s*(?:::)?deluge::l10n\s*;")
_UI_RELATIVE = re.compile(
    r"\bnamespace\s+deluge::ui\b|\bnamespace\s+l10n\s*=\s*(?:::)?deluge::ui::l10n\s*;"
)
_QUALIFIED_ID = re.compile(_QUALIFIER + r"String::(?P<name>" + _LEGACY + ")")
_QUALIFIED_CALL = re.compile(
    _QUALIFIER + r"(?P<fn>get|getView|shortLabel|shortForm)(?=\s*\()"
)
_QUALIFIED_TYPE = re.compile(_QUALIFIER + r"(?P<name>String|kNumStrings)\b")
_LEGACY_USING = re.compile(r"\busing\s+(?:::)?(?:deluge::)?l10n::String\s*;")
_BARE_ID_OF_TYPE = re.compile(r"(?<![\w:.>])String::(?P<name>" + _LEGACY + ")")
_BARE_TYPE = re.compile(r"(?<![\w:.>\"])String\b(?!\s*[(\"])")
_BARE_ID = re.compile(r"(?<![\w:])(?P<name>" + _LEGACY + ")")
_LEFT = re.compile(r"(?P<name>" + _LEGACY + ")")
_LANGUAGE_ASSIGNMENT = re.compile(
    r"^[ \t]*(?:::)?(?:deluge::)?l10n::chosenLanguage\s*=\s*&?\s*(?:::)?(?:deluge::)?l10n::built_in::english\s*;[ \t]*\n",
    re.MULTILINE,
)
_LANGUAGE_STATEMENT = r"(?:::)?(?:deluge::)?l10n::chosenLanguage\s*=\s*&?\s*(?:::)?(?:deluge::)?l10n::built_in::english\s*;"
_LANGUAGE_HOOK = re.compile(
    r"^[ \t]*before_(?:all|each)\(\[\]\s*\{\s*"
    + _LANGUAGE_STATEMENT
    + r"\s*\}\);[ \t]*\n",
    re.MULTILINE,
)
_LANGUAGE_INLINE = re.compile(r"\{\s*" + _LANGUAGE_STATEMENT + r"\s*\}")
_LANGUAGE_INCLUDE = re.compile(
    r'^#include "gui/l10n/language\.h"[ \t]*\n', re.MULTILINE
)
_LANGUAGE_NAMED = re.compile(r"\bchosenLanguage\b|\bbuilt_in::|\bLanguage\b")
SKIP_FILE = "l10n-respell: skip-file"
KEEP_LINE = "l10n-respell: keep"
_UPSTREAM = re.compile(r"origin/main|upstream", re.IGNORECASE)
_STD = re.compile(r"^import[ \t]+std(?:\.compat)?[ \t]*;")
_HEADERS = {
    "strings.h": "deluge.ui.l10n.id",
    "l10n.h": "deluge.ui.l10n",
    "short_label.h": "deluge.ui.l10n",
}
_INCLUDE = re.compile(
    r'^#include "gui/l10n/(?P<header>strings|l10n|short_label)\.h"[ \t]*(?://[^\n]*)?\n',
    re.MULTILINE,
)
_INCLUDE_LINE = re.compile(r"^#include[ \t]+[^\n]*\n", re.MULTILINE)
_MODULE_DECLARATION = re.compile(
    r"^(?:export[ \t]+)?module[ \t]+[\w.:]+[ \t]*;[ \t]*\n", re.MULTILINE
)
_IMPORT = re.compile(r"^(?:export[ \t]+)?import[ \t]+[^;\n]+;[ \t]*\n", re.MULTILINE)
_FUNCTIONS = {
    "get": "c_str",
    "getView": "text",
    "shortLabel": "label",
    "shortForm": "short_text",
}
_TYPES = {"String": "TextId", "kNumStrings": "kTextCount"}


class RespellError(Exception):
    """A name the script cannot respell."""


def names_by_legacy(legacy: dict[str, str]) -> dict[str, str]:
    """Each legacy enumerator's catalog key, from legacy_names.json's key → legacy name."""
    return {name: key for key, name in legacy.items()}


def respell(source: str, names: dict[str, str]) -> str:
    """@p source with every legacy spelling respelled; RespellError names one it cannot."""
    if SKIP_FILE in source:
        return source

    def key(match: re.Match[str]) -> str | None:
        """The key for the legacy name @p match found, or None to leave a name only a comment mentions."""
        name = match["name"]
        if match.string.startswith("##", match.end()):
            return _pasted_key(name, names)
        if name in names:
            return names[name]
        if _kinds(match.string)[match.start()] == _COMMENT:
            return None
        raise RespellError(f"{name}: no catalog key has this legacy name")

    def id_of(prefix: str, match: re.Match[str]) -> str:
        found = key(match)
        return match[0] if found is None else f"{prefix}TextId::{found}"

    legacy_using = any(
        _kinds(source)[m.start()] == _CODE for m in _LEGACY_USING.finditer(source)
    )
    source = _sub(
        _ALIAS, lambda m: f"namespace {m['name']} = deluge::ui::l10n;", source, _CODE
    )
    relative = _UI_RELATIVE.search(source) is not None

    def qualifier(match: re.Match[str]) -> str:
        if match["q"] == "l10n::" and relative:
            return "l10n::"
        return UI_QUALIFIER

    source = _sub(_QUALIFIED_ID, lambda m: id_of(qualifier(m), m), source)
    source = _sub(_QUALIFIED_CALL, lambda m: qualifier(m) + _FUNCTIONS[m["fn"]], source)
    source = _sub(_QUALIFIED_TYPE, lambda m: qualifier(m) + _TYPES[m["name"]], source)
    if legacy_using:
        source = _sub(_BARE_ID_OF_TYPE, lambda m: id_of("", m), source)
        source = _sub(_BARE_TYPE, lambda m: "TextId", source, _CODE)
    elif relative:
        source = _sub(_BARE_ID_OF_TYPE, lambda m: id_of("l10n::", m), source)
    source = _sub(_BARE_ID, lambda m: id_of("", m), source)
    kinds = _kinds(source)
    for left in _LEFT.finditer(source):
        if kinds[left.start()] == _CODE:
            raise RespellError(
                f"{left['name']}: qualified by a String this file does not declare"
            )
    source = _respell_includes(source)
    source = _LANGUAGE_HOOK.sub("", source)
    source = _LANGUAGE_ASSIGNMENT.sub("", source)
    source = _LANGUAGE_INLINE.sub("{}", source)
    if _LANGUAGE_INCLUDE.search(source):
        rest = _LANGUAGE_INCLUDE.sub("", source)
        if not _LANGUAGE_NAMED.search(_code_only(rest)):
            source = rest
    return source


# What a source position is: code, a comment, a quoted string or character, or kept (a quoted span in a comment, a
# comment on a line quoting upstream, or a line marked `l10n-respell: keep`).
_CODE, _COMMENT, _QUOTED, _KEPT = range(4)


def _kinds(source: str) -> list[int]:
    """Each position of @p source's kind."""
    kinds = [_CODE] * (len(source) + 1)
    at, end = 0, len(source)
    while at < end:
        two = source[at : at + 2]
        if two == "//":
            stop = source.find("\n", at)
            stop = end if stop < 0 else stop
            kinds[at:stop] = [_COMMENT] * (stop - at)
            at = stop
        elif two == "/*":
            stop = source.find("*/", at + 2)
            stop = end if stop < 0 else stop + 2
            kinds[at:stop] = [_COMMENT] * (stop - at)
            at = stop
        elif source[at] == '"' or (
            source[at] == "'" and not (at and source[at - 1].isalnum())
        ):
            quote, stop = source[at], at + 1
            while stop < end and source[stop] not in (quote, "\n"):
                stop += 2 if source[stop] == "\\" else 1
            stop = min(stop + 1, end)
            kinds[at:stop] = [_QUOTED] * (stop - at)
            at = stop
        else:
            at += 1
    start = 0
    for line in source.splitlines(keepends=True):
        stop = start + len(line)
        if KEEP_LINE in line:
            kinds[start:stop] = [_KEPT] * (stop - start)
        else:
            upstream = _UPSTREAM.search(line) is not None
            for quoted in re.finditer(r'"[^"\n]*"', line):
                for i in range(start + quoted.start(), start + quoted.end()):
                    if kinds[i] == _COMMENT:
                        kinds[i] = _KEPT
            if upstream:
                kinds[start:stop] = [
                    _KEPT if k == _COMMENT else k for k in kinds[start:stop]
                ]
        start = stop
    return kinds


def _sub(
    pattern: re.Pattern[str], replace, source: str, only: int | None = None
) -> str:
    """@p pattern replaced in @p source where it starts in code or a comment (or only in @p only's kind); never in a
    quoted or kept span."""
    kinds = _kinds(source)

    def one(match: re.Match[str]) -> str:
        kind = kinds[match.start()]
        if kind in (_QUOTED, _KEPT) or (only is not None and kind != only):
            return match[0]
        return replace(match)

    return pattern.sub(one, source)


def _code_only(source: str) -> str:
    """@p source with everything but code blanked."""
    kinds = _kinds(source)
    return "".join(
        c if kinds[i] == _CODE or c == "\n" else " " for i, c in enumerate(source)
    )


def _pasted_key(name: str, names: dict[str, str]) -> str:
    """The key prefix a token-pasted legacy name (`STRING_FOR_LFO##n`) pastes onto: the keys of the names it can make
    share it, each followed by the number the paste adds."""
    made = {
        legacy[len(name) :]: key
        for legacy, key in names.items()
        if legacy.startswith(name) and legacy[len(name) :].isdigit()
    }
    prefixes = {
        key[: len(key) - len(suffix)]
        for suffix, key in made.items()
        if suffix and key.endswith(suffix)
    }
    if len(prefixes) != 1 or not all(
        key.endswith(suffix) for suffix, key in made.items()
    ):
        raise RespellError(
            f"{name}##: no catalog keys share one prefix for what this name pastes"
        )
    return prefixes.pop()


def _respell_includes(source: str) -> str:
    found = list(_INCLUDE.finditer(source))
    if not found:
        return source
    modules = {_HEADERS[m["header"] + ".h"] for m in found}
    if "deluge.ui.l10n" in modules or re.search(
        r"^import[ \t]+deluge\.ui\.l10n[ \t]*;", source, re.MULTILINE
    ):
        modules.discard("deluge.ui.l10n.id")
    first = found[0].start()
    source = _INCLUDE.sub("", source)
    for module in sorted(modules):
        if not re.search(
            rf"^import[ \t]+{re.escape(module)}[ \t]*;", source, re.MULTILINE
        ):
            source = _place_import(source, f"import {module};\n", first)
    return source


def _place_import(source: str, line: str, first: int) -> str:
    """@p line added to the import run it belongs in: after a module declaration, or else after the last include, or
    else the file's first; std first and the rest by name. With no such run, a new one after the declaration or the
    last include, or at @p first."""
    declaration = _MODULE_DECLARATION.search(source)
    includes = list(_INCLUDE_LINE.finditer(source))
    if declaration:
        after = declaration.end()
    elif includes:
        after = includes[-1].end()
    else:
        after = None
    run = _import_run(source, 0 if after is None else after)
    if run is None and after is None:
        return source[:first] + line + source[first:]
    if run is None:
        if declaration:
            return source[:after] + line + source[after:]
        return source[:after] + "\n" + line + source[after:]
    at = run[0]
    for imported in _IMPORT.finditer(source, run[0], run[1]):
        text = imported[0]
        if not _STD.match(text) and text.strip() > line.strip():
            break
        at = imported.end()
    return source[:at] + line + source[at:]


def _import_run(source: str, start: int) -> tuple[int, int] | None:
    """The span of the first run of import lines at or after @p start, past blank lines only; None if code or an
    include comes first."""
    at = start
    while at < len(source) and source[at] == "\n":
        at += 1
    begin = at
    for imported in _IMPORT.finditer(source, at):
        if imported.start() != at:
            break
        at = imported.end()
    return None if at == begin else (begin, at)


def _files(paths: list[Path]) -> list[Path]:
    files: list[Path] = []
    for path in paths:
        if path.is_dir():
            files.extend(
                p for p in path.rglob("*") if p.is_file() and p.suffix in SUFFIXES
            )
        else:
            files.append(path)
    return sorted(files)


def run(paths: list[Path], legacy_names: Path = LEGACY_NAMES) -> list[Path]:
    """Respell every source file under @p paths; returns the files written. RespellError names the first refused."""
    names = names_by_legacy(json.loads(legacy_names.read_text(encoding="utf-8")))
    written: list[Path] = []
    refused: list[str] = []
    for path in _files(paths):
        source = path.read_text(encoding="utf-8")
        try:
            result = respell(source, names)
        except RespellError as error:
            refused.append(f"{path}: {error}")
            continue
        if result != source:
            path.write_text(result, encoding="utf-8")
            written.append(path)
    if refused:
        raise RespellError("\n".join(refused))
    return written


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("paths", nargs="+", type=Path)
    parser.add_argument("--legacy-names", type=Path, default=LEGACY_NAMES)
    args = parser.parse_args(argv)
    try:
        written = run(args.paths, args.legacy_names)
    except RespellError as error:
        print(
            f"l10n_respell: refused (other files were written):\n{error}",
            file=sys.stderr,
        )
        return 1
    print(f"l10n_respell: {len(written)} files respelled")
    return 0


if __name__ == "__main__":
    sys.exit(main())
