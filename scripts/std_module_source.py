"""The std and std.compat module sources, copied from the standard library into the build tree.

Usage: std_module_source.py <*.modules.json> <out-dir> [--overlay <dir>]

Writes <out-dir>/std.cppm and <out-dir>/std.compat.cppm from the sources the manifest names (relative to it), only when
their content changes. libstdc++ 15's std.cc exports thread facilities unconditionally, which a build without gthreads
(the device's newlib libstdc++) lacks; guard() wraps those exports in the guards GCC 16's std.cc uses.

Each module's declarations after its module declaration move to <out-dir>/<name>.body.h, a system header the unit
includes (split()): clang-tidy, which judges every declaration an import brings in, then treats the library's as the
library's (as it does a textual include's) and not as ours to lint.

Each source ignores every warning (quiet()): CMake compiles it with the options, warnings included, of each target that
imports it, and the library's code is not ours to hold to them.

With --overlay, <dir>/bits/indirect.h is a fixed copy of the library's (libstdc++ 16 and later), for a directory the
build searches before the library's own: its std::pmr aliases name their targets unqualified
(`using indirect = indirect<_Tp, ...>;`), which, once `import std;` has brought std::pmr::indirect in, a later textual
<memory> resolves to the alias itself. qualify_aliases() names std::indirect and std::polymorphic. Without an
indirect.h in the library the overlay holds none.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

# The guard GCC 16's std.cc puts on each export libstdc++ 15 leaves unguarded.
GUARDS = {
    "__cpp_lib_atomic_wait": [
        "atomic_flag_notify_all",
        "atomic_flag_notify_one",
        "atomic_flag_wait",
        "atomic_flag_wait_explicit",
        "atomic_notify_all",
        "atomic_notify_one",
        "atomic_wait",
        "atomic_wait_explicit",
    ],
    "_GLIBCXX_HAS_GTHREADS": [
        "condition_variable",
        "condition_variable_any",
        "cv_status",
        "notify_all_at_thread_exit",
        "pmr::synchronized_pool_resource",
        "mutex",
        "recursive_mutex",
        "recursive_timed_mutex",
        "timed_mutex",
        "shared_mutex",
        "shared_timed_mutex",
    ],
    "__cpp_lib_latch": ["latch"],
    "__cpp_lib_semaphore": ["binary_semaphore", "counting_semaphore"],
    "__cpp_lib_jthread": ["jthread"],
}
GUARD_OF = {
    f"using std::{name};": macro for macro, names in GUARDS.items() for name in names
}


def guard(text: str) -> str:
    """@p text with each export GUARD_OF names wrapped in its guard, unless the line before already opens one."""
    lines = text.splitlines(keepends=True)
    out: list[str] = []
    for line in lines:
        macro = GUARD_OF.get(line.strip())
        if macro is not None and not (out and out[-1].strip().startswith("#if")):
            out += [
                f"#if {macro}\n",
                line if line.endswith("\n") else line + "\n",
                "#endif\n",
            ]
        else:
            out.append(line)
    return "".join(out)


# The libstdc++ std::pmr aliases that name their std template unqualified.
UNQUALIFIED_ALIAS = re.compile(r"\busing (indirect|polymorphic) = (?=\1<)")


def qualify_aliases(text: str) -> str:
    """@p text with the std::pmr indirect and polymorphic aliases naming std::indirect and std::polymorphic."""
    return UNQUALIFIED_ALIAS.sub(r"using \1 = std::", text)


QUIET = '#pragma clang diagnostic ignored "-Weverything"\n'


def quiet(text: str) -> str:
    """@p text with every warning off from its start: after `module;`, the global module fragment's opening, else after
    the module declaration (nothing may come before either), else at the top."""
    if QUIET in text:
        return text
    for opening in (r"^module;\n", r"^export module [\w.:]+;\n"):
        match = re.search(opening, text, re.MULTILINE)
        if match:
            return text[: match.end()] + QUIET + text[match.end() :]
    return QUIET + text


MODULE_DECLARATION = re.compile(r"^export module [\w.:]+;\n", re.MULTILINE)


def split(text: str, name: str) -> tuple[str, str | None]:
    """@p text as the module unit and the body it includes (<name>.body.h): the unit to its module declaration, the
    body, a system header, everything after; else @p text whole and no body."""
    match = MODULE_DECLARATION.search(text)
    if not match:
        return text, None
    unit = text[: match.end()] + f'#include "{name}.body.h"\n'
    return unit, "#pragma clang system_header\n" + text[match.end() :]


def write_if_changed(path: Path, text: str) -> None:
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("manifest", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument(
        "--overlay", type=Path, help="write a fixed bits/indirect.h here"
    )
    options = parser.parse_args(argv)
    manifest, out = options.manifest, options.out
    sources = {
        m["logical-name"]: m["source-path"]
        for m in json.loads(manifest.read_text()).get("modules", [])
    }
    missing = [name for name in ("std", "std.compat") if name not in sources]
    if missing:
        print(
            f"std_module_source: {manifest} names no {', '.join(missing)} module",
            file=sys.stderr,
        )
        return 1
    out.mkdir(parents=True, exist_ok=True)
    for name in ("std", "std.compat"):
        text = (manifest.parent / sources[name]).read_text()
        unit, body = split(guard(text) if name == "std" else text, name)
        write_if_changed(out / f"{name}.cppm", quiet(unit))
        if body is None:
            (out / f"{name}.body.h").unlink(missing_ok=True)
        else:
            write_if_changed(out / f"{name}.body.h", body)
    if options.overlay is not None:
        bits = options.overlay / "bits"
        bits.mkdir(parents=True, exist_ok=True)
        library = (manifest.parent / sources["std"]).parent / "indirect.h"
        fixed = bits / "indirect.h"
        if library.exists():
            write_if_changed(fixed, qualify_aliases(library.read_text()))
        else:
            fixed.unlink(missing_ok=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
