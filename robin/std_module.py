"""The sources of `import std`, and the prelude every C++ compile includes first.

Usage: std_module.py <out> <clang> <flags every compile starts with...>

Does what _deluge_std_module_sources in cmake/deluge_std_module.cmake does: lists the headers the standard library's own
module source reads, then has scripts/std_module_source.py and scripts/std_prelude.py write the fixed copies and the
prelude from that. The list is also this command's depfile.
"""

import json
import os
import re
import subprocess
import sys
from pathlib import Path

HEADERS = ["fstream", "setjmp.h", "bits/indirect.h"]


def find_manifest(clang, flags):
    libcxx = "-stdlib=libc++" in flags or sys.platform == "darwin"
    name = "libc++.modules.json" if libcxx else "libstdc++.modules.json"
    # A bare-metal clang does not search its sysroot's lib/ for it.
    for flag in flags:
        if flag.startswith("--sysroot="):
            path = flag.removeprefix("--sysroot=") + "/lib/" + name
            if os.path.exists(path):
                return path
    found = subprocess.run(
        [clang, *flags, f"-print-file-name={name}"],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()
    if not os.path.exists(found):
        # Homebrew's clang does not look here, where its own library is.
        found = os.path.join(
            os.path.dirname(os.path.dirname(clang)), "lib", "c++", name
        )
    if not os.path.exists(found):
        sys.exit(f"{clang} finds no {name}")
    return found


def main(out, clang, *flags):
    manifest = find_manifest(clang, flags)
    folder = os.path.dirname(manifest)
    modules = json.loads(Path(manifest).read_text())["modules"]
    std = next(m for m in modules if m["logical-name"] == "std")
    source = os.path.normpath(os.path.join(folder, std["source-path"])).replace(
        "\\", "/"
    )
    searched = std.get("local-arguments", {}).get("system-include-directories", [])
    searched = [
        os.path.normpath(os.path.join(folder, d)).replace("\\", "/") for d in searched
    ]

    depfile = os.path.join(out, "std.d")
    listing = [
        clang,
        *flags,
        "-w",
        "-Wno-reserved-module-identifier",
        *(f"-isystem{d}" for d in searched),
    ]
    subprocess.run([*listing, "-M", "-MF", depfile, "-x", "c++", source], check=True)

    # On Windows clang separates some of the names with `\\`. Elsewhere in a depfile that is an escape.
    listed = re.sub(r"\\(?=[^\s#\\])", "/", Path(depfile).read_text())
    Path(depfile).write_text(listed)
    if os.path.basename(manifest).startswith("libc++"):
        config = re.search(r"([^ \t\n\\]+)/__config[ \t\n\\]", listed)
        if not config:
            sys.exit(f"a compile of {source} reads no <__config>")
        include = config[1]
    else:
        include = os.path.dirname(os.path.dirname(source))

    def script(name, *args):
        subprocess.run([sys.executable, f"scripts/{name}", *args], check=True)

    overlay = os.path.join(out, "overlay")
    script(
        "std_module_source.py", manifest, out, "--overlay", overlay, "--deps", depfile
    )
    script("std_prelude.py", depfile, include, os.path.join(out, "prelude.h"))

    # Which headers need fixing depends on the library. Robin is told of all, so the others pass through.
    for header in HEADERS:
        path = Path(overlay, header)
        if not path.exists():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f"#pragma clang system_header\n#include_next <{header}>\n")
    with open(depfile, "a") as deps:
        deps.write(f"\nmanifest: {manifest}\n")


if __name__ == "__main__":
    main(*sys.argv[1:])
