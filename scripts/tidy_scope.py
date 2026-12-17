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

import functools
import json
import os
import re
import shlex
import shutil
import subprocess
import threading
from dataclasses import dataclass
from pathlib import Path

import check_layers

REPO = Path(__file__).resolve().parent.parent

# clang-tidy's major version, which .clang-tidy's check families are reviewed against: a new major enables new checks.
# Within it, clang-tidy is the one installed with the compiler, at its version (find_tidy, version_problem).
TIDY_MAJOR = "23"
# Compiler launchers a compile database's command may start with.
LAUNCHERS = frozenset({"ccache", "sccache"})

# The checks principle 3 names that a tool can see: the house names, no C arrays, no mutable globals, no macros, no
# unscoped enums. check_shape.py counts them; check_tidy.py leaves them to it.
SHAPE_CHECKS: tuple[str, ...] = (
    "readability-identifier-naming",
    "modernize-avoid-c-arrays",
    "cppcoreguidelines-avoid-non-const-global-variables",
    "cppcoreguidelines-macro-usage",
    "cppcoreguidelines-use-enum-class",
)

# The other names clang-tidy runs a shape check under. A config that enables a family (cppcoreguidelines-*) enables
# the alias too, so turning a shape check off means turning its aliases off.
SHAPE_ALIASES: dict[str, tuple[str, ...]] = {
    "modernize-avoid-c-arrays": (
        "cppcoreguidelines-avoid-c-arrays",
        "hicpp-avoid-c-arrays",
    ),
}

SOURCE_SUFFIXES = frozenset({".c", ".cc", ".cpp", ".cxx", ".cppm"})
HEADER_SUFFIXES = frozenset({".h", ".hh", ".hpp"})
# Vendor code, wherever it sits.
SKIPPED_SEGMENTS = frozenset({"third_party"})
# Inside a crate (a directory holding Cargo.toml): its C ABI header directory (include/, rule 8) and its build output.
# C, or generated, not the C++ house style. A C++ library's own include/ is judged.
CRATE_SEGMENTS = frozenset({"include", "target", "build"})
# The platform directory holds the device crate and the host BSP's shims of system headers, not a C++ library.
SKIPPED_DIRECTORIES = frozenset({"platform"})
# Desktop-only sources: the device database's flags (no threads, no filesystem) cannot compile them.
HOST_ONLY = ("src/plugin/resources/host_seams.",)

# Flags the device database carries that clang's front end does not accept.
DROPPED_FLAGS = frozenset(
    {"-mthumb-interwork", "-fdevirtualize-at-ltrans", "-fuse-linker-plugin"}
)
# Flags whose value follows them, dropped with it.
# The configurations a multi-config build tree builds, as they name its object directories.
CONFIGURATIONS = frozenset({"Debug", "Release", "RelWithDebInfo"})
DROPPED_WITH_VALUE = frozenset({"-o", "-MF", "-MT", "-MQ"})

DIAGNOSTIC = re.compile(
    r"^(?P<path>[^:]+):(?P<line>\d+):\d+: (?P<level>warning|error): (?P<message>.*?)(?: \[(?P<check>[\w.,-]+)\])?$"
)


# An error clang-tidy reports with no file position: a missing input, a flag the driver refuses.
UNLOCATED_ERROR = re.compile(r"^error: .*\[clang-diagnostic-error\]$")


@dataclass(frozen=True)
class Finding:
    file: str
    line: int
    check: str
    message: str


def shape_check_of(check: str) -> str | None:
    """The shape check @p check is, by its own name or an alias, or None."""
    if check in SHAPE_CHECKS:
        return check
    return next(
        (shape for shape, aliases in SHAPE_ALIASES.items() if check in aliases), None
    )


def general_checks() -> str:
    """A --checks value turning off every shape check and its aliases: general lint only."""
    names = [
        *SHAPE_CHECKS,
        *(alias for aliases in SHAPE_ALIASES.values() for alias in aliases),
    ]
    return ",".join("-" + name for name in names)


def in_scope(config: check_layers.Config, repo: Path, rel_path: str) -> bool:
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
    if SKIPPED_SEGMENTS.intersection(parts[2:-1]):
        return False
    if rel_path.startswith(HOST_ONLY):
        return False
    return not any(
        part in CRATE_SEGMENTS and (repo.joinpath(*parts[:i]) / "Cargo.toml").is_file()
        for i, part in enumerate(parts[:-1])
        if i >= 2
    )


def scope_files(config: check_layers.Config, repo: Path) -> list[str]:
    """Every file in scope, repo-relative and sorted."""
    src = repo / "src"
    if not src.is_dir():
        return []
    files = (p.relative_to(repo).as_posix() for p in src.rglob("*") if p.is_file())
    return sorted(f for f in files if in_scope(config, repo, f))


def entry_for(database: list[dict], config: check_layers.Config, rel_path: str) -> dict:
    """The compile entry @p rel_path is checked with.

    A file that imports a C++ module has its own entries, whose module maps (an `@….modmap` argument, relative to the
    entry's directory) name the module interfaces it imports: it takes the one whose map has been built, else its
    first. Any other file borrows: the libraries are unity-built, so their own files are not database entries, and a
    file takes an entry naming its library's root in the same language (a C file a C entry, anything else a C++ one),
    else the app's (an entry under the legacy tree), whose include path sees every library.
    """
    own = [
        e
        for e in database
        if e["file"].endswith("/" + rel_path)
        and any(is_module_map(a) for a in arguments(e))
    ]
    if own:
        return next((e for e in own if map_built(e)), own[0])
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
    return entry if entry is not None else database[0]


def map_built(entry: dict) -> bool:
    """Whether every module map @p entry names has been written (the build writes it, with the interfaces it names)."""
    return all(
        (Path(entry["directory"]) / a[1:]).exists()
        for a in arguments(entry)
        if is_module_map(a)
    )


def flags_for(
    database: list[dict], config: check_layers.Config, rel_path: str
) -> tuple[str, list[str]]:
    """The directory and arguments to compile @p rel_path with (entry_for()), minus the input and output.

    An entry whose module map is built keeps it. Any other C++ entry leaves its map behind (a borrowed entry's names
    that entry's imports; an unbuilt one names nothing yet) and takes every module its configuration built instead
    (built_modules), so the file may import any of them: build_modules() builds them first. A module the entry's own
    flags name keeps that file: a tree may build one module more than once (std for Thumb and for ARM), and only the
    entry's own loads into its compile.
    """
    entry = entry_for(database, config, rel_path)
    if (
        any(is_module_map(a) for a in arguments(entry))
        and map_built(entry)
        and entry["file"].endswith("/" + rel_path)
    ):
        return entry["directory"], compile_flags(entry, keep_module_map=True)
    flags = compile_flags(entry, keep_module_map=False)
    configuration = configuration_of(entry)
    if Path(rel_path).suffix != ".c" and configuration is not None:
        named = {module_name(f) for f in flags if f.startswith("-fmodule-file=")}
        flags += [
            f
            for f in built_modules(entry["directory"], configuration)
            if module_name(f) not in named
        ]
    return entry["directory"], flags


def module_name(flag: str) -> str:
    """The module a `-fmodule-file=NAME=PATH` argument names."""
    return flag.removeprefix("-fmodule-file=").split("=", 1)[0]


def output_of(entry: dict) -> str | None:
    """The object @p entry writes (its -o argument), or None."""
    args = arguments(entry)
    if "-o" in args[:-1]:
        return args[args.index("-o") + 1]
    return entry.get("output")


# A target's objects are under CMakeFiles/<target>.dir/.
TARGET_DIR = re.compile(r"(?:^|/)CMakeFiles/([^/]+)\.dir/")


def module_targets(database: list[dict]) -> dict[str, list[str]]:
    """The targets that own module interfaces (a `.cppm` entry's object names its target), by build directory."""
    found: dict[str, set[str]] = {}
    for entry in database:
        if not entry["file"].endswith(".cppm"):
            continue
        match = TARGET_DIR.search(output_of(entry) or "")
        if match:
            found.setdefault(entry["directory"], set()).add(match.group(1))
    return {directory: sorted(targets) for directory, targets in found.items()}


def cmake_of(directory: str) -> str:
    """The cmake that configured the build tree at @p directory (its cache's CMAKE_COMMAND), else `cmake`."""
    cache = Path(directory) / "CMakeCache.txt"
    if cache.exists():
        for line in cache.read_text(errors="replace").splitlines():
            if line.startswith("CMAKE_COMMAND:"):
                return line.partition("=")[2]
    return "cmake"


def build_modules(
    database: list[dict], entries: list[dict], run=subprocess.run
) -> str | None:
    """Build, for every build tree and configuration @p entries compile in, the targets of that tree that own module
    interfaces, so the interfaces a checked file imports exist; None, or why the build failed. A built tree is a
    no-op for ninja. The C entries need no module."""
    targets = module_targets(database)
    wanted = sorted(
        {
            (e["directory"], configuration)
            for e in entries
            if not e["file"].endswith(".c")
            and (configuration := configuration_of(e)) is not None
            and e["directory"] in targets
        }
    )
    with _BUILD_LOCK:
        for directory, configuration in wanted:
            if (directory, configuration) in _BUILT:
                continue
            problem = _build(directory, configuration, targets[directory], run)
            if problem:
                return problem
            _BUILT.add((directory, configuration))
            built_modules.cache_clear()
    return None


# The trees and configurations build_modules() has built in this process, each built once.
_BUILT: set[tuple[str, str]] = set()
_BUILD_LOCK = threading.Lock()


def _build(directory: str, configuration: str, targets: list[str], run) -> str | None:
    """Build @p targets of the tree at @p directory for @p configuration; None, or why it failed."""
    command = [
        cmake_of(directory),
        "--build",
        directory,
        "--config",
        configuration,
        "--target",
        *targets,
    ]
    result = run(command, capture_output=True, text=True)
    if result.returncode == 0:
        return None
    tail = "\n".join((result.stdout + result.stderr).splitlines()[-20:])
    return f"building the module interfaces failed ({' '.join(command)}); run ./dbt configure?\n{tail}"


def configuration_of(entry: dict) -> str | None:
    """The build configuration @p entry's object is built for (a component of its -o path), or None."""
    args = arguments(entry)
    if "-o" not in args[:-1]:
        return None
    output = Path(args[args.index("-o") + 1])
    return next((part for part in output.parts if part in CONFIGURATIONS), None)


@functools.cache
def built_modules(directory: str, configuration: str) -> list[str]:
    """Every module interface built under @p directory for @p configuration, as the `-fmodule-file=NAME=PATH`
    arguments of the module maps there, in first-seen order: a file that borrows an entry may import any of them. A
    build tree nested in @p directory (a directory holding its own CMakeCache.txt) lends none: its maps name paths
    from its own top."""
    found: dict[str, None] = {}
    top = Path(directory)
    for modmap in sorted(top.rglob("*.modmap")):
        if configuration not in modmap.parts:
            continue
        if any(
            (parent / "CMakeCache.txt").exists()
            for parent in modmap.parents
            if parent != top and top in parent.parents
        ):
            continue
        for line in modmap.read_text().splitlines():
            for arg in shlex.split(line):
                if arg.startswith("-fmodule-file="):
                    found.setdefault(arg)
    return list(found)


def arguments(entry: dict) -> list[str]:
    """A database entry's compile command, as arguments."""
    return entry.get("arguments") or shlex.split(entry["command"])


def is_module_map(arg: str) -> bool:
    """Whether @p arg is the response file CMake gives a scanned source, naming the module interfaces it imports."""
    return arg.startswith("@") and arg.endswith(".modmap")


def compile_flags(entry: dict, keep_module_map: bool) -> list[str]:
    """@p entry's arguments minus the compiler, the input, the output and dependency-file flags (and its module map,
    unless @p keep_module_map)."""
    kept, skip = [], False
    for arg in arguments(entry)[1:]:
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
            or (is_module_map(arg) and not keep_module_map)
        ):
            continue
        kept.append(arg)
    return kept


def compiler_of(database: list[dict]) -> str | None:
    """The compiler @p database's first entry runs, past a launcher such as ccache; None for an empty database."""
    if not database:
        return None
    entry = database[0]
    args = entry.get("arguments") or shlex.split(entry["command"])
    while args and Path(args[0]).name in LAUNCHERS:
        args = args[1:]
    return args[0] if args else None


def find_tidy(env: dict[str, str], compiler: str | None, on_path: str | None) -> str:
    """The clang-tidy to run: $CLANG_TIDY if set; else the one installed beside @p compiler, where it is or where its
    links lead (clang-tidy-23 beside clang++-23, else clang-tidy); else the one on PATH.

    clang-tidy reads the module interfaces the compiler built (BMIs), which only a clang-tidy of the same LLVM build
    can be relied on to read.
    """
    if env.get("CLANG_TIDY"):
        return env["CLANG_TIDY"]
    if compiler:
        found = shutil.which(compiler) or compiler
        places = [Path(found), Path(found).resolve()]
        for place in places:
            suffix = place.name.removeprefix("clang++").removeprefix("clang")
            for name in dict.fromkeys((f"clang-tidy{suffix}", "clang-tidy")):
                candidate = place.parent / name
                if candidate.is_file():
                    return str(candidate)
    return on_path or "clang-tidy"


def version_problem(tidy: str, compiler: str | None) -> str | None:
    """Why @p tidy cannot check this build, or None: it must be at TIDY_MAJOR and at @p compiler's exact version."""
    version = tidy_version(tidy)
    if not version:
        return f"clang-tidy {TIDY_MAJOR}.x is required (not found: {tidy})"
    if version.split(".")[0] != TIDY_MAJOR:
        return f"clang-tidy {TIDY_MAJOR}.x is required (found {version}: {tidy})"
    compiler_version = tidy_version(compiler) if compiler else ""
    if compiler_version and compiler_version != version:
        return (
            f"clang-tidy {version} ({tidy}) does not match the compiler ({compiler}, {compiler_version}); it must be "
            "the clang-tidy installed with it, which reads the module interfaces it builds"
        )
    return None


@functools.cache
def build_compiler() -> str | None:
    """The compiler build/compile_commands.json names, or None without one."""
    path = REPO / "build" / "compile_commands.json"
    if not path.exists():
        return None
    return compiler_of(json.loads(path.read_text()))


@functools.cache
def tidy_binary() -> str:
    return find_tidy(dict(os.environ), build_compiler(), shutil.which("clang-tidy"))


def tidy_version(binary: str) -> str:
    try:
        out = subprocess.run(
            [binary, "--version"], capture_output=True, text=True, check=True
        ).stdout
    except (OSError, subprocess.CalledProcessError):
        return ""
    match = re.search(r"version (\d+\.\d+\.\d+)", out)
    return match.group(1) if match else ""


def tidy_command(
    repo: Path,
    rel_path: str,
    flags: list[str],
    checks: str | None,
    line_ranges: list[list[int]] | None,
) -> list[str]:
    """The clang-tidy command for @p rel_path: its diagnostics limited to that file, @p checks if given, and no error
    limit, so error-level warnings past clang's default 20 never stop the file being judged."""
    absolute = str(repo / rel_path)
    command = [
        tidy_binary(),
        "--quiet",
        f"--header-filter=^{re.escape(absolute)}$",
        "--extra-arg=-ferror-limit=0",
    ]
    if checks is not None:
        command.append(f"--checks={checks}")
    if line_ranges is not None:
        command.append(
            "--line-filter=" + json.dumps([{"name": absolute, "lines": line_ranges}])
        )
    command += [absolute, "--"]
    if Path(rel_path).suffix in HEADER_SUFFIXES:
        command += ["-x", "c++-header"]
    return command + flags


def run_tidy(
    repo: Path,
    rel_path: str,
    directory: str,
    flags: list[str],
    checks: str | None,
    line_ranges: list[list[int]] | None = None,
) -> str:
    """clang-tidy's output for @p rel_path (tidy_command's)."""
    result = subprocess.run(
        tidy_command(repo, rel_path, flags, checks, line_ranges),
        cwd=directory,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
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
        if UNLOCATED_ERROR.match(line):
            errors.append(line)
            continue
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
