"""Every C++ file under src/ reaches the standard library by import: no textual C++ standard header.

C++ library headers become `import std;`; a C header (<cXXX>) becomes `import std.compat;` unless the file uses
one of its macros (modules carry none), and headers that are only macros (<cassert>, <climits>, ...) and *.h headers
stay textual. One import per file, where the first replaced include was; in a module unit, right after the module
declaration (a global module fragment holds only preprocessor directives).

Usage:
    scripts/check_std_imports.py [FILE...]        # report (no files: every C++ file under src/)
    scripts/check_std_imports.py --fix [FILE...]  # rewrite in place
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
SUFFIXES = {".h", ".hpp", ".cpp", ".cppm", ".inl"}

STD_HEADERS = frozenset(
    [
        "algorithm",
        "any",
        "array",
        "atomic",
        "barrier",
        "bit",
        "bitset",
        "charconv",
        "chrono",
        "codecvt",
        "compare",
        "complex",
        "concepts",
        "condition_variable",
        "coroutine",
        "deque",
        "exception",
        "execution",
        "expected",
        "filesystem",
        "flat_map",
        "flat_set",
        "format",
        "forward_list",
        "fstream",
        "functional",
        "future",
        "generator",
        "initializer_list",
        "iomanip",
        "ios",
        "iosfwd",
        "iostream",
        "istream",
        "iterator",
        "latch",
        "limits",
        "list",
        "locale",
        "map",
        "mdspan",
        "memory",
        "memory_resource",
        "mutex",
        "new",
        "numbers",
        "numeric",
        "optional",
        "ostream",
        "print",
        "queue",
        "random",
        "ranges",
        "ratio",
        "regex",
        "scoped_allocator",
        "semaphore",
        "set",
        "shared_mutex",
        "source_location",
        "span",
        "spanstream",
        "sstream",
        "stack",
        "stacktrace",
        "stdexcept",
        "stdfloat",
        "stop_token",
        "streambuf",
        "string",
        "string_view",
        "syncstream",
        "system_error",
        "text_encoding",
        "thread",
        "tuple",
        "type_traits",
        "typeindex",
        "typeinfo",
        "unordered_map",
        "unordered_set",
        "utility",
        "valarray",
        "variant",
        "vector",
    ]
)
# The C headers std.compat replaces, with the macros that keep one textual in a file that uses them.
COMPAT_MACROS = {
    "cstdint": r"\b(U?INT(8|16|32|64|MAX|PTR|_LEAST\d+|_FAST\d+)_(MAX|MIN|C)|SIZE_MAX|PTRDIFF_(MAX|MIN)"
    r"|U?INTMAX_C|WCHAR_(MAX|MIN)|SIG_ATOMIC_(MAX|MIN))\b",
    "cstddef": r"\b(offsetof|NULL)\b",
    "cstring": r"\bNULL\b",
    "cmath": r"\b(NAN|INFINITY|HUGE_VAL[FL]?|M_[A-Z0-9_]+|FP_[A-Z]+|MATH_ERR\w*)\b",
    "cstdlib": r"\b(EXIT_SUCCESS|EXIT_FAILURE|RAND_MAX|NULL|MB_CUR_MAX)\b",
    "cstdio": r"\b(EOF|BUFSIZ|SEEK_(SET|CUR|END)|stdout|stderr|stdin|NULL|FILENAME_MAX|L_tmpnam|TMP_MAX|_IO[FLN]BF)\b",
    "cctype": r"(?!)",
    "cwchar": r"\b(WEOF|WCHAR_(MAX|MIN)|NULL)\b",
    "ctime": r"\b(CLOCKS_PER_SEC|NULL|TIME_UTC)\b",
}
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([a-z_]+)[>"]\s*(//.*)?$')
IMPORT = re.compile(r"^\s*import\s+(std|std\.compat)\s*;\s*$")
MODULE = re.compile(r"^(export\s+)?module\s+[\w.:]+\s*;")
# Comments and string literals, which name a macro without using it.
NOT_CODE = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"', re.DOTALL)


def rewrite(text: str) -> str:
    """@p text with its replaceable standard includes and std imports folded into one import."""
    lines = text.splitlines(keepends=True)
    code = NOT_CODE.sub(" ", text)
    compat = False
    hits = []
    for i, line in enumerate(lines):
        if m := IMPORT.match(line):
            hits.append(i)
            compat |= m.group(1) == "std.compat"
        elif m := INCLUDE.match(line):
            name = m.group(1)
            if name in STD_HEADERS:
                hits.append(i)
            elif name in COMPAT_MACROS and not re.search(COMPAT_MACROS[name], code):
                hits.append(i)
                compat = True
    module_line = next((i for i, l in enumerate(lines) if MODULE.match(l)), None)
    if hits:
        _fold(
            lines,
            hits,
            "import std.compat;\n" if compat else "import std;\n",
            module_line,
        )
    return "".join(lines)


def _fold(
    lines: list[str], hits: list[int], statement: str, module_line: int | None
) -> None:
    """Replaces the lines @p hits with one @p statement: at the first of them, or after the module declaration."""
    at = hits[0] if module_line is None or hits[0] > module_line else None
    for i in hits:
        lines[i] = ""
    if at is None:
        lines[module_line] += statement
    else:
        lines[at] = statement


def files(args: list[str]) -> list[Path]:
    if args:
        return [
            REPO / a
            for a in args
            if Path(a).suffix in SUFFIXES and a.startswith("src/")
        ]
    return sorted(
        p for p in (REPO / "src").rglob("*") if p.suffix in SUFFIXES and p.is_file()
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--fix", action="store_true", help="rewrite the files in place")
    parser.add_argument("files", nargs="*")
    options = parser.parse_args(argv)
    found = 0
    for path in files(options.files):
        if not path.exists():
            continue
        text = path.read_text()
        new = rewrite(text)
        if new == text:
            continue
        if options.fix:
            path.write_text(new)
        else:
            print(
                f"{path.relative_to(REPO)}: include the standard library by import (scripts/check_std_imports.py --fix)"
            )
            found += 1
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
