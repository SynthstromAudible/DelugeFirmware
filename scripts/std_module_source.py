"""The std and std.compat module sources, copied from the standard library into the build tree.

Usage: std_module_source.py <*.modules.json> <out-dir>

Writes <out-dir>/std.cppm and <out-dir>/std.compat.cppm from the sources the manifest names (relative to it), only when
their content changes. libstdc++ 15's std.cc exports thread facilities unconditionally, which a build without gthreads
(the device's newlib libstdc++) lacks; guard() wraps those exports in the guards GCC 16's std.cc uses.
"""

from __future__ import annotations

import json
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


def write_if_changed(path: Path, text: str) -> None:
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def main(argv: list[str]) -> int:
    manifest, out = Path(argv[0]), Path(argv[1])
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
        write_if_changed(out / f"{name}.cppm", guard(text) if name == "std" else text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
