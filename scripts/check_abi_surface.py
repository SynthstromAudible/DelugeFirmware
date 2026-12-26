#!/usr/bin/env python3
# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""The libdeluge C ABI's surface: every declared function, where it is defined, and who calls it.

Declarations are read from ``include/libdeluge/`` and each crate's ``include/deluge_*.h``. A function is *defined* by
a Rust ``fn`` in ``src/platform/device/src`` or a library crate's ``src`` (a root-workspace member under ``src/`` or
``tests/trees``), or by a C/C++ body in ``src/``. A header in ``EXTERNAL`` is defined by a dependency outside this
repository instead, and each of its functions counts as defined only when an ``abi_pin!`` reaches it in that crate.
Mocks in ``tests/`` are reported apart, because a mock of a function nobody calls keeps nothing alive.

``--pins`` requires an ``abi_pin!`` for every Rust definition and every Rust ``extern "C"`` import of a declared
function, each by a pin that reaches it (see ``pinned``). A crate's ``#[cfg(test)]`` stubs are exempt.

Callers are counted by name, per area:
- ``app``: ``src/deluge``;
- ``tests``: ``tests/``, excluding the mocks' own definitions;
- ``rust``: ``src/platform/device/src``, ``tests/harness`` and the library crates' and the excluded src/ crates'
  directories, excluding the definitions.

Comments are ignored.

Usage:
    scripts/check_abi_surface.py              # the table
    scripts/check_abi_surface.py --dead       # declared functions nothing calls
    scripts/check_abi_surface.py --check      # exit 1 if a declared function has no definition
    scripts/check_abi_surface.py --pins       # exit 1 if a declared function Rust defines or imports has no abi_pin!
    scripts/check_abi_surface.py --tags       # exit 1 if a declared function's doc has no [task]/[audio]/[isr] tag
    scripts/check_abi_surface.py --noexcept   # exit 1 if a declared function does not end DELUGE_NOEXCEPT
    scripts/check_abi_surface.py NAME...      # the rows for these functions
"""

import argparse
import re
import subprocess
import sys
from collections.abc import Callable
from pathlib import Path

import tomllib

ROOT = Path(__file__).resolve().parent.parent
CRATE_HEADERS = sorted(
    p
    for p in (ROOT / "src").glob("**/include/deluge_*.h")
    if "third_party" not in p.parts
)
HEADERS = sorted((ROOT / "include" / "libdeluge").glob("*.h")) + CRATE_HEADERS

BLOCK_COMMENT = re.compile(r"/\*.*?\*/", re.DOTALL)
LINE_COMMENT = re.compile(r"//[^\n]*")
# An optional noexcept spelling or `__attribute__((...))` (one level of nested parens allowed, e.g.
# `__attribute__((format(printf, 1, 2)))`), any number of either, in any order, trailing the parameter list.
_QUALIFIER = r"(?:DELUGE_CONTRACT_NOEXCEPT|DELUGE_NOEXCEPT|noexcept|__attribute__\s*\(\((?:[^()]|\([^()]*\))*\)\))"
# A declaration: one to four type words or stars, a name, a parameter list, trailing qualifiers (group
# `qualifiers`), a `;`.
DECLARATION = re.compile(
    r"(?m)^[ \t]*((?:[A-Za-z_]\w*[ \t\*]+){1,4})([A-Za-z_]\w*)\s*\(([^;{()]|\([^;{()]*\))*\)\s*(?P<qualifiers>(?:"
    + _QUALIFIER
    + r"\s*)*);"
)
NOT_A_RETURN_TYPE = {"typedef", "return", "if", "while", "sizeof", "define"}
# A calling-context tag: a context a function may be called from. Not part of a longer bracketed expression
# (`arr[isr]`, `x[0][task]`), so an index in a code example is not read as a tag.
TAG = re.compile(r"(?<![\w\]])\[(task|audio|isr)\]")
# The lines a doc block is made of: `///`, `/**` and the ` *` continuation lines of a `/** */` block.
DOC_LINE = re.compile(r"^\s*(?:///|/\*\*|\*)")


def strip_comments(text: str) -> str:
    return LINE_COMMENT.sub("", BLOCK_COMMENT.sub("", text))


def declared() -> dict[str, Path]:
    names: dict[str, Path] = {}
    for header in HEADERS:
        for match in DECLARATION.finditer(strip_comments(header.read_text())):
            words = match.group(1).split()
            if words and words[0] not in NOT_A_RETURN_TYPE:
                names.setdefault(match.group(2), header)
    return names


def blank_comments(text: str) -> str:
    """`text` with every comment's characters replaced by spaces, newlines kept, so offsets and line numbers still
    match `text`."""

    def blank(match: re.Match[str]) -> str:
        return re.sub(r"[^\n]", " ", match.group())

    return LINE_COMMENT.sub(blank, BLOCK_COMMENT.sub(blank, text))


def untagged(headers: list[Path] = HEADERS) -> list[str]:
    """Declared functions with no context tag in their doc block or in a `///<` comment on the declaration.

    Each declaration is located by its match in the comment-blanked header, not by searching for its name. Its doc
    block is the `///`, `/**` or ` *` lines directly above it; any other line, such as a `//` banner, ends it."""
    missing = []
    for header in headers:
        text = header.read_text()
        lines = text.splitlines()
        for match in DECLARATION.finditer(blank_comments(text)):
            words = match.group(1).split()
            if not words or words[0] in NOT_A_RETURN_TYPE:
                continue
            first = text.count("\n", 0, match.start(2))
            last = text.count("\n", 0, match.end())
            doc = []
            i = first - 1
            while i >= 0 and DOC_LINE.match(lines[i]):
                doc.append(lines[i])
                i -= 1
            trailing = [
                line[line.index("///<") :]
                for line in lines[first : last + 1]
                if "///<" in line
            ]
            if not TAG.search("\n".join(doc + trailing)):
                missing.append(match.group(2))
    return missing


def not_noexcept(headers: list[Path] = HEADERS) -> list[str]:
    """Declared functions whose declaration does not end `DELUGE_NOEXCEPT` before its `;`, as `name (header:line)`."""
    missing = []
    for header in headers:
        text = blank_comments(header.read_text())
        for match in DECLARATION.finditer(text):
            words = match.group(1).split()
            if not words or words[0] in NOT_A_RETURN_TYPE:
                continue
            # The contract's entry points are noexcept except in host builds, where a spec's violation throws.
            if not re.search(
                r"\bDELUGE_(?:CONTRACT_)?NOEXCEPT\b", match.group("qualifiers")
            ):
                line = text.count("\n", 0, match.start(2)) + 1
                missing.append(
                    f"{match.group(2)} ({header.relative_to(ROOT).as_posix()}:{line})"
                )
    return missing


def fetched_vendor(repo: Path) -> Callable[[Path], bool]:
    """A predicate for untracked files under a `third_party/` directory: a cache a build fetched, not project code."""
    result = subprocess.run(
        ["git", "ls-files", "-z"], cwd=repo, capture_output=True, check=False
    )
    tracked = (
        set(result.stdout.decode().split("\0")) if result.returncode == 0 else set()
    )

    def skip(path: Path) -> bool:
        rel = path.relative_to(repo)
        return "third_party" in rel.parts and rel.as_posix() not in tracked

    return skip


def source_files(*roots: str, suffixes: tuple[str, ...]) -> list[Path]:
    files = []
    vendored = fetched_vendor(ROOT)
    for root in roots:
        for path in (ROOT / root).rglob("*"):
            if (
                path.suffix in suffixes
                and "target" not in path.parts
                and not vendored(path)
                and path.is_file()
            ):
                files.append(path)
    return files


WORKSPACE = tomllib.loads((ROOT / "Cargo.toml").read_text())["workspace"]
# Root-workspace members outside the library crates: the device crate and the harnesses are scanned by path
# (BSP_SRC, HARNESS), the host link helper is a build dependency with no C ABI, and the differential crates are tests.
# The members that are not library crates: the device crate (scanned as src/platform/device/src, its pins beside what
# they pin), the host link, and the harnesses. A crate beside the device crate (build_identity) is a library.
NOT_LIBRARIES = ("src/platform/device", "src/platform/host/link")
NOT_LIBRARY_TREES = ("tests/harness/", "tests/component/")


def _library(relative: str) -> bool:
    return relative not in NOT_LIBRARIES and not f"{relative}/".startswith(
        NOT_LIBRARY_TREES
    )


def workspace_members() -> dict[Path, str]:
    """Every library crate of the root workspace (its members, less NOT_LIBRARIES), by resolved directory, mapped to its
    package name."""
    found: dict[Path, str] = {}
    for member in WORKSPACE["members"]:
        for directory in sorted(ROOT.glob(member)):
            if not (directory / "Cargo.toml").is_file():
                continue
            if not _library(directory.relative_to(ROOT).as_posix()):
                continue
            manifest = tomllib.loads((directory / "Cargo.toml").read_text())
            found[directory.resolve()] = manifest["package"]["name"].replace("-", "_")
    return found


def workspace_excluded() -> list[Path]:
    """The directories under src/ the root workspace excludes, resolved. They are scanned for callers like the
    members, but no pin reaches them."""
    return [
        (ROOT / e).resolve()
        for e in WORKSPACE.get("exclude", [])
        if e.startswith("src/")
    ]


MEMBERS = workspace_members()
RUST = source_files(
    "src/platform/device/src",
    "tests/harness",
    *(d.relative_to(ROOT).as_posix() for d in (*MEMBERS, *workspace_excluded())),
    suffixes=(".rs",),
)
CXX_APP = source_files("src/deluge", suffixes=(".c", ".cpp", ".cppm", ".h", ".hpp"))
# The base tier's C++ bodies of its own crate-style headers (the contract's violation path), counted with the app.
CXX_BASE = source_files("src/base", suffixes=(".c", ".cpp", ".cppm", ".h", ".hpp"))
CXX_TESTS = source_files("tests", suffixes=(".c", ".cpp", ".cppm", ".h", ".hpp", ".rs"))


def cxx_definition(name: str) -> re.Pattern[str]:
    """A C/C++ body for `name`: a type-like prefix at the start of a line, the name, a parameter list, a `{`."""
    return re.compile(
        r'(?m)^[ \t]*(?:extern\s+"C"\s+)?(?:\[\[[^\]]*\]\]\s*)?(?:[A-Za-z_][\w:<>]*[ \t\*&]+)+'
        + re.escape(name)
        + r"\s*\([^;{}]*\)\s*(?:noexcept|DELUGE_NOEXCEPT)?\s*\{"
    )


def rust_definition(name: str) -> re.Pattern[str]:
    """A Rust definition of `name`: `fn name` followed by its signature and a `{` (no `;` in between) -- not a bare
    `fn name(...);` inside an `unsafe extern "C" { ... }` import block, which merely declares an external symbol --
    or any item exported as `name` (`yield` is a Rust keyword, so it is exported by name)."""
    return re.compile(
        r"\bfn\s+"
        + re.escape(name)
        + r"\b[^;{]*\{|export_name\s*=\s*\""
        + re.escape(name)
        + r"\""
    )


ABI_PIN = re.compile(r"abi_pin!\s*\(\s*(?:in\s+([\w:]+)\s*:)?([^)]*)\)", re.DOTALL)
# The rename arm, `abi_pin!(sys_name => local_name)`: the two sides are the bindgen name and the item that
# defines it, which differ only when the C name isn't a legal Rust identifier (a keyword). `local_name` then
# spells the C name as a raw identifier (`r#yield`), so stripping the `r#` recovers it.
ABI_PIN_RENAME = re.compile(r"^(\w+)\s*=>\s*(?:r#)?(\w+)$")
BSP_SRC = ROOT / "src" / "platform" / "device" / "src"
HARNESS = ROOT / "tests" / "harness"
# Headers whose functions a dependency defines outside this repository, by the crate name `abi/pins.rs` pins them
# `in`. Its source is not here to scan, so the pin, which checks each function against the header, stands for the
# definition: a function with no pin into the crate is reported undefined.
EXTERNAL: dict[str, str] = {
    # deluge-sdk's `deluge-audio-format`, at the pin in src/platform/device/Cargo.toml.
    "audio_format.h": "deluge_audio_format",
    # deluge-sdk's `deluge-events-decode` (feature `c-abi`), at the same pin.
    "events.h": "deluge_events_decode",
    # deluge-sdk's `deluge-events-emit` (feature `c-abi`, device builds), at the same pin; a host build's C++ log sink
    # defines the same functions, and the header's bench entry and host registrations are defined here.
    "trace.h": "deluge_events_emit",
}
# `extern "C" { ... }` (optionally `unsafe`): an import block, as opposed to `extern "C" fn`, a definition.
EXTERN_BLOCK = re.compile(r'\bextern\s+"C"\s*\{')
EXTERN_FN = re.compile(r"\bfn\s+([A-Za-z_]\w*)\s*\(")

# Where a Rust item lives, for matching it to the pin that checks it: the file's repo-relative path for
# `src/platform/device/src` and `tests/harness`, whose pins sit beside what they pin, or the crate's package name for
# a library crate's `src`, which `abi/pins.rs` pins through the `in path:` form.
Scope = str


def crate_names() -> dict[str, Scope]:
    """Every name `src/platform/device/src` can spell an in-tree crate by, mapped to that crate's scope: the crate's own
    name, and any `alias = { package = "crate" ... }` rename in `src/platform/device/Cargo.toml`."""
    names: dict[str, Scope] = {}
    for package in MEMBERS.values():
        names[package] = package
    cargo = (ROOT / "src" / "platform" / "device" / "Cargo.toml").read_text()
    for alias, package in re.findall(
        r'(?m)^([\w-]+)\s*=\s*\{[^}\n]*package\s*=\s*"([^"]+)"', cargo
    ):
        crate = package.replace("-", "_")
        if crate in names:
            names[alias.replace("-", "_")] = names[crate]
    return names


def scope_of(path: Path) -> Scope | None:
    """The scope a pin must name to check an item in `path`, or None for a file no pin reaches."""
    if path.is_relative_to(BSP_SRC) or path.is_relative_to(HARNESS):
        return path.relative_to(ROOT).as_posix()
    for directory, package in MEMBERS.items():
        if path.is_relative_to(directory / "src"):
            return package
    return None


def pinned() -> dict[str, set[Scope]]:
    """Every C name pinned by an `abi_pin!` in `src/platform/device/src` or `tests/harness`, with the scope each pin
    checks. A plain or rename pin checks the item in scope at the invocation: the definition or import in its own file.
    The `in path:` form checks the named crate's item, a definition or an import. A name counts as pinned only for the
    scope its pin reaches, so neither stands in for the other: a crate's import of a function the BSP defines is pinned
    apart from the BSP's definition, and a pin of the import alone leaves the definition unchecked and reported.
    Likewise a pin beside the host definition does not cover the device one in another file."""
    crates = crate_names()
    names: dict[str, set[Scope]] = {}
    for path in RUST:
        if not (path.is_relative_to(BSP_SRC) or path.is_relative_to(HARNESS)):
            continue
        for match in ABI_PIN.finditer(strip_comments(path.read_text(errors="replace"))):
            module, body = match.group(1), match.group(2)
            scope = path.relative_to(ROOT).as_posix()
            if module:
                segments = module.split("::")
                if segments[0] == "crate" and len(segments) > 1:
                    scope = (BSP_SRC / f"{segments[1]}.rs").relative_to(ROOT).as_posix()
                elif segments[0] not in ("self", "super"):
                    scope = crates.get(segments[0], segments[0])
            rename = ABI_PIN_RENAME.match(body.strip())
            if rename:
                names.setdefault(rename.group(2), set()).add(scope)
                continue
            for n in body.split(","):
                if n.strip():
                    names.setdefault(n.strip(), set()).add(scope)
    return names


CFG_TEST = re.compile(r"#\[cfg\(test\)\]")


def strip_cfg_test(text: str) -> str:
    """`text` without its `#[cfg(test)]` items: a crate's unit-test stubs of a header function are linked only into
    that crate's own test binary, where there is no `sys` to pin them against."""
    out, pos = [], 0
    for attr in CFG_TEST.finditer(text):
        if attr.start() < pos:
            continue
        end = attr.end()
        while end < len(text) and text[end] not in "{;":
            end += 1
        if end < len(text) and text[end] == "{":
            depth = 1
            end += 1
            while depth and end < len(text):
                depth += {"{": 1, "}": -1}.get(text[end], 0)
                end += 1
        else:
            end += 1
        out.append(text[pos : attr.start()])
        pos = end
    out.append(text[pos:])
    return "".join(out)


def rust_items(decls: dict[str, Path]) -> dict[str, set[tuple[Scope, str]]]:
    """Every header-declared function a pinnable Rust scope defines or imports: name -> {(scope, "def"|"import")}.
    An import is a `fn` inside an `extern "C" { ... }` block; a definition is what `rust_definition` matches."""
    items: dict[str, set[tuple[Scope, str]]] = {}
    for path in RUST:
        scope = scope_of(path)
        if scope is None:
            continue
        text = strip_cfg_test(strip_comments(path.read_text(errors="replace")))
        for block in EXTERN_BLOCK.finditer(text):
            depth, end = 1, block.end()
            while depth and end < len(text):
                depth += {"{": 1, "}": -1}.get(text[end], 0)
                end += 1
            for fn in EXTERN_FN.finditer(text, block.end(), end):
                if fn.group(1) in decls:
                    items.setdefault(fn.group(1), set()).add((scope, "import"))
        for name in decls:
            if name in text and rust_definition(name).search(text):
                items.setdefault(name, set()).add((scope, "def"))
    return items


def scan(name: str) -> dict[str, int]:
    word = re.compile(r"\b" + re.escape(name) + r"\b")
    row = {"rust_def": 0, "cxx_def": 0, "mock": 0, "app": 0, "tests": 0, "rust": 0}
    areas = (
        [(p, "rust") for p in RUST]
        + [(p, "app") for p in CXX_APP + CXX_BASE]
        + [(p, "tests") for p in CXX_TESTS]
    )
    for path, area in areas:
        if path in HEADERS:
            continue
        text = path.read_text(errors="replace")
        if name not in text:
            continue
        text = strip_comments(text)
        definition = (
            rust_definition(name) if path.suffix == ".rs" else cxx_definition(name)
        )
        defs = len(definition.findall(text))
        uses = len(word.findall(text)) - defs
        if area == "tests":
            row["mock"] += defs
        else:
            row["rust_def" if path.suffix == ".rs" else "cxx_def"] += defs
        row[area] += uses
    return row


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("names", nargs="*")
    parser.add_argument("--dead", action="store_true")
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--pins", action="store_true")
    parser.add_argument("--tags", action="store_true")
    parser.add_argument("--noexcept", action="store_true")
    args = parser.parse_args()

    decls = declared()
    names = args.names or sorted(decls)
    pins = pinned()
    undefined = []
    print(f"{'function':48} {'header':22} def mock  app tests rust")
    for name in names:
        row = scan(name)
        defined = row["rust_def"] + row["cxx_def"]
        crate = EXTERNAL.get(decls[name].name) if name in decls else None
        if not defined and crate in pins.get(name, ()):
            defined = 1
        callers = row["app"] + row["tests"] + row["rust"]
        if not defined:
            undefined.append(name)
        if args.dead and callers:
            continue
        if args.check and defined:
            continue
        header = decls[name].name if name in decls else "-"
        print(
            f"{name:48} {header:22} {defined:3} {row['mock']:4} {row['app']:4} {row['tests']:5} {row['rust']:4}"
        )
    unpinned = []
    if args.pins:
        items = rust_items(decls)
        for name in names:
            for scope, kind in sorted(items.get(name, ())):
                if scope not in pins.get(name, ()):
                    where = scope if "/" in scope else f"crate {scope}"
                    unpinned.append(name)
                    print(f"unpinned: {name} ({kind} in {where})")
    missing = untagged() if args.tags else []
    for name in missing:
        print(f"untagged: {name}")
    throwing = not_noexcept() if args.noexcept else []
    for entry in throwing:
        print(f"not DELUGE_NOEXCEPT: {entry}")
    if (args.check and undefined) or unpinned or missing or throwing:
        if undefined and args.check:
            print(f"{len(undefined)} declared function(s) with no definition")
        if unpinned:
            print(f"{len(unpinned)} Rust definition(s) or import(s) with no abi_pin!")
        if missing:
            print(
                f"{len(missing)} declared function(s) with no [task]/[audio]/[isr] tag"
            )
        if throwing:
            print(f"{len(throwing)} declared function(s) not ending DELUGE_NOEXCEPT")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
