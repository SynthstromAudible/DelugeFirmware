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

import contextlib
import fcntl
import functools
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import tempfile
import threading
import time
from dataclasses import dataclass
from pathlib import Path

import check_layers

REPO = Path(__file__).resolve().parent.parent

# The oldest clang-tidy major .clang-tidy's check families are reviewed against. A newer major is accepted: clang-tidy
# must be the one installed with the compiler, at its exact version (find_tidy, version_problem), and a development
# LLVM ($DELUGE_LLVM_ROOT) may be a major ahead of the toolchain pack.
TIDY_MIN_MAJOR = 23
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
# The sources a C++ compile entry is for: a file borrows only an entry of its own language, never an assembler's.
CXX_SUFFIXES = SOURCE_SUFFIXES - {".c"}
# Vendor code, wherever it sits.
SKIPPED_SEGMENTS = frozenset({"third_party"})
# Inside a crate (a directory holding Cargo.toml): its C ABI header directory (include/, rule 8) and its build output.
# C, or generated, not the C++ house style. A C++ library's own include/ is judged.
CRATE_SEGMENTS = frozenset({"include", "target", "build"})
# The platform directory holds the device crate and the host BSP's shims of system headers, not a C++ library.
SKIPPED_DIRECTORIES = frozenset({"platform"})
# Desktop-only sources: the device database's flags (no threads, no filesystem) cannot compile them, and the device
# build leaves the log library's host sink and the contract's host violation path out.
HOST_ONLY = (
    "src/plugin/resources/host_seams.",
    "src/base/log/host_sink.",
    "src/base/contract/violation_host.",
)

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
                and Path(e["file"]).suffix in ({".c"} if is_c else CXX_SUFFIXES)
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
    (built_modules), so the file may import any of them: build_modules() builds them first. A tree builds std once per
    set of language options (Thumb and ARM on the device), and only the one the entry's own target's maps name loads
    into its compile: those come first.
    """
    entry = entry_for(database, config, rel_path)
    if (
        any(is_module_map(a) for a in arguments(entry))
        and map_built(entry)
        and entry["file"].endswith("/" + rel_path)
    ):
        return entry["directory"], compile_flags(entry, keep_module_map=True)
    return entry["directory"], borrowed_flags(entry, Path(rel_path).suffix == ".c")


def borrowed_flags(entry: dict, c: bool) -> list[str]:
    """@p entry's arguments for a file other than its own, or one whose map is not built yet: its map left behind,
    every module its configuration built, one of each name, its own target's first and then those built in its
    instruction set (built_modules)."""
    flags = compile_flags(entry, keep_module_map=False)
    configuration = configuration_of(entry)
    if not c and configuration is not None:
        named = {module_name(f) for f in flags if f.startswith("-fmodule-file=")}
        flags += [
            f
            for f in built_modules(
                entry["directory"],
                configuration,
                target_dir(entry),
                instruction_set(arguments(entry)),
            )
            if module_name(f) not in named
        ]
    return flags


def module_name(flag: str) -> str:
    """The module a `-fmodule-file=NAME=PATH` argument names."""
    return flag.removeprefix("-fmodule-file=").split("=", 1)[0]


def output_of(entry: dict) -> str | None:
    """The object @p entry writes (its -o argument), or None."""
    args = arguments(entry)
    if "-o" in args[:-1]:
        return args[args.index("-o") + 1]
    return entry.get("output")


def cmake_of(directory: str) -> str:
    """The cmake that configured the build tree at @p directory (its cache's CMAKE_COMMAND), else `cmake`."""
    cache = Path(directory) / "CMakeCache.txt"
    if cache.exists():
        for line in cache.read_text(errors="replace").splitlines():
            if line.startswith("CMAKE_COMMAND:"):
                return line.partition("=")[2]
    return "cmake"


def build_modules(
    entries: list[dict], run=subprocess.run, borrowing: bool = False
) -> str | None:
    """Build what @p entries' C++ compiles import, so a checked file's imports load: in each build tree and
    configuration, their module maps (the build's scan writes them), then the modules the maps name, and no others. With
    @p borrowing (a checked file compiles without a map of its own, borrowed_flags()), every module interface the
    configuration builds comes first (_build_interfaces()): such a file may import any of them. std and std.compat (one
    pair for each set of language options CMake built them for) belong to no target, and ninja names them: they are
    built by path. A library's modules are outputs ninja learns only from its scan, so they are built by the interface
    objects that write them (interface_objects()). None, or why the build failed. Nothing built in this process is
    built again."""
    maps: dict[tuple[str, str], set[str]] = {}
    for e in entries:
        if e["file"].endswith(".c"):
            continue
        for a in arguments(e):
            if is_module_map(a):
                maps.setdefault((e["directory"], configuration_of(e) or ""), set()).add(
                    a[1:]
                )
    with _BUILD_LOCK:
        for (directory, configuration), wanted in sorted(maps.items()):
            todo = sorted(m for m in wanted if (directory, m) not in _BUILT)
            if not todo:
                continue
            problem = _build(directory, configuration, ["--", *todo], run)
            if problem:
                return problem
            modules: set[str] = set()
            for m in todo:
                path = Path(directory) / m
                for line in path.read_text().splitlines() if path.exists() else []:
                    for arg in shlex.split(line):
                        if arg.startswith("-fmodule-file="):
                            modules.add(
                                arg.removeprefix("-fmodule-file=").split("=", 1)[1]
                            )
            modules = {m for m in modules if (directory, m) not in _BUILT}
            interfaces = (
                borrowing and (directory, f"interfaces:{configuration}") not in _BUILT
            )
            known = (
                _outputs(directory, configuration, run)
                if modules or interfaces
                else set()
            )
            if interfaces:
                problem = _build_interfaces(directory, configuration, known, run)
                if problem:
                    return problem
            if modules:
                paths = modules & known
                objects, targets = interface_objects(
                    directory, configuration, modules - paths, known
                )
                if (directory, f"interfaces:{configuration}") in _BUILT:
                    objects = set()
                outputs = sorted(paths | objects)
                for what in (
                    ["--", *outputs] if outputs else None,
                    ["--target", *sorted(targets)] if targets else None,
                ):
                    if what:
                        problem = _build(directory, configuration, what, run)
                        if problem:
                            return problem
            _BUILT.update((directory, m) for m in (*todo, *modules))
            built_modules.cache_clear()
    return None


def interface_objects(
    directory: str, configuration: str, modules: set[str], known: set[str]
) -> tuple[set[str], set[str]]:
    """The objects among @p known (_outputs()) whose compiles write @p modules, and the targets to build whole for the
    modules no object is found for. An interface's own module map names the module it writes; where none of its target's
    maps names a module, every interface of the target is taken."""
    by_target: dict[str, set[str]] = {}
    for o in known:
        if (
            INTERFACE_OBJECT.search(o)
            and (not configuration or configuration in Path(o).parts)
            and (t := TARGET_DIR.search(o))
        ):
            by_target.setdefault(o[: t.end()], set()).add(o)
    writers: dict[str, dict[str, str]] = {}
    objects: set[str] = set()
    targets: set[str] = set()
    for m in modules:
        t = TARGET_DIR.search(m)
        if t is None:
            continue
        target = m[: t.end()]
        candidates = by_target.get(target)
        if not candidates:
            targets.add(t.group(1))
            continue
        if target not in writers:
            writers[target] = {
                module: o for o in candidates if (module := _written(directory, o))
            }
        writer = writers[target].get(m)
        objects |= {writer} if writer else candidates
    return objects, targets


def _written(directory: str, interface: str) -> str | None:
    """The module @p interface's compile writes (its module map's -fmodule-output), or None where it has no map."""
    try:
        text = (Path(directory) / f"{interface}.modmap").read_text()
    except OSError:
        return None
    return next(
        (
            a.removeprefix("-fmodule-output=")
            for line in text.splitlines()
            if "-fmodule-output=" in line
            for a in shlex.split(line)
            if a.startswith("-fmodule-output=")
        ),
        None,
    )


def _build_interfaces(
    directory: str, configuration: str, known: set[str], run
) -> str | None:
    """Compile every module interface's object ninja lists for @p configuration in the tree at @p directory, once a
    process: each compile writes its module (BMI), and ninja orders their imports. A file that borrows an entry may
    import any module its configuration builds (built_modules()), not only those its entry's map names, so on a fresh
    tree they must all exist before the first borrowed check. None, or why the build failed."""
    key = (directory, f"interfaces:{configuration}")
    if key in _BUILT:
        return None
    interfaces = sorted(
        o
        for o in known
        if INTERFACE_OBJECT.search(o)
        and (not configuration or configuration in Path(o).parts)
    )
    if interfaces:
        problem = _build(directory, configuration, ["--", *interfaces], run)
        if problem:
            return problem
    _BUILT.add(key)
    return None


# The object a module interface's compile writes beside its BMI.
INTERFACE_OBJECT = re.compile(r"\.cppm\.(o|obj)$")


def _outputs(directory: str, configuration: str, run) -> set[str]:
    """The outputs ninja names in the tree at @p directory for @p configuration (its `-t targets all`)."""
    chosen = ["--config", configuration] if configuration else []
    result = run(
        [
            cmake_of(directory),
            "--build",
            directory,
            *chosen,
            "--",
            "-t",
            "targets",
            "all",
        ],
        capture_output=True,
        text=True,
    )
    return {
        line.rpartition(": ")[0]
        for line in (result.stdout or "").splitlines()
        if ": " in line
    }


# The module maps and modules build_modules() has built in this process, by build tree.
_BUILT: set[tuple[str, str]] = set()
_BUILD_LOCK = threading.Lock()


# A target's outputs are under CMakeFiles/<target>.dir/.
TARGET_DIR = re.compile(r"(?:^|[/=])CMakeFiles/([^/]+)\.dir/")


@contextlib.contextmanager
def tree_lock(directory: str | Path):
    """Holds the build tree at @p directory's .build.lock, the lock dbt's builds take: ninja does not guard a tree
    against a second ninja, and two building one module (BMI) at once leave a compile that reads it without one. A
    tree that does not exist has nothing to guard (its build reports it missing)."""
    if not Path(directory).is_dir():
        yield
        return
    with open(Path(directory) / ".build.lock", "a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        yield


def current_database(path: Path, run=subprocess.run) -> list[dict] | str:
    """The compile database at @p path as its build tree has it now: the tree first regenerates whatever a changed
    CMakeLists.txt left stale (a no-op otherwise), holding the tree's lock, as a build does. A gate that read the
    database before then would check against the build before: a file new since has no entry of its own. The entries,
    or why there are none."""
    if not path.exists():
        return f"{path} is missing; run ./dbt configure"
    directory = str(path.parent)
    command = [cmake_of(directory), "--build", directory, "--target", "build.ninja"]
    with tree_lock(directory):
        result = run(command, capture_output=True, text=True)
        if result.returncode != 0:
            tail = "\n".join((result.stdout + result.stderr).splitlines()[-20:])
            return f"regenerating the build at {directory} failed; run ./dbt configure?\n{tail}"
        return json.loads(path.read_text())


def _build(directory: str, configuration: str, what: list[str], run) -> str | None:
    """Build @p what (`--` and output paths, or `--target` and targets) in the tree at @p directory for @p
    configuration (empty in a single-configuration tree); None, or why it failed."""
    chosen = ["--config", configuration] if configuration else []
    command = [cmake_of(directory), "--build", directory, *chosen, *what]
    with tree_lock(directory):
        result = run(command, capture_output=True, text=True)
    if result.returncode == 0:
        return None
    tail = "\n".join((result.stdout + result.stderr).splitlines()[-20:])
    shown = " ".join(command[: 4 + len(chosen)] + what[1:4]) + (
        " ..." if len(what) > 4 else ""
    )
    return f"building the modules the checked files import failed ({shown}); run ./dbt configure?\n{tail}"


def configuration_of(entry: dict) -> str | None:
    """The build configuration @p entry's object is built for (a component of its -o path), or None."""
    args = arguments(entry)
    if "-o" not in args[:-1]:
        return None
    output = Path(args[args.index("-o") + 1])
    return next((part for part in output.parts if part in CONFIGURATIONS), None)


def target_dir(entry: dict) -> str | None:
    """The directory of @p entry's target's objects and maps (`<binary dir>/CMakeFiles/<target>.dir`), or None."""
    match = re.match(r"^(.*?CMakeFiles/[^/]+\.dir)/", output_of(entry) or "")
    return str(Path(entry["directory"]) / match.group(1)) if match else None


def instruction_set(args: list[str]) -> str | None:
    """The instruction set @p args compile for, "arm" or "thumb" (the last of -marm and -mthumb, as the compiler takes
    it), or None where they name neither."""
    found = None
    for arg in args:
        if arg in ("-marm", "-mthumb"):
            found = arg[2:]
    return found


# A word of a compile command that names a module map or an instruction set, and what a quoted map or flag looks like.
MAP_WORD = re.compile(r"(?<!\S)(?:@\S+\.modmap|-marm|-mthumb)(?!\S)")
QUOTED_MAP_WORD = re.compile(r"""["']@|\\ |["']-m(?:arm|thumb)""")


def map_words(entry: dict) -> list[str]:
    """@p entry's arguments that name a module map or an instruction set, in order. A command with none of them quoted
    is matched as text: splitting each of the device database's commands as a shell would takes many seconds."""
    command = entry.get("command")
    if (
        entry.get("arguments") is None
        and command
        and not QUOTED_MAP_WORD.search(command)
    ):
        return MAP_WORD.findall(command)
    return [
        a for a in arguments(entry) if a in ("-marm", "-mthumb") or is_module_map(a)
    ]


@functools.cache
def map_instruction_sets(directory: str) -> dict[Path, str | None]:
    """The instruction set each module map named in @p directory's compile database is written for, by the map's
    path: the set its entry compiles for (instruction_set). Empty where the tree has no database."""
    database = Path(directory) / "compile_commands.json"
    if not database.exists():
        return {}
    sets: dict[Path, str | None] = {}
    for entry in json.loads(database.read_text()):
        args = map_words(entry)
        for arg in args:
            if is_module_map(arg):
                sets[Path(entry["directory"], arg[1:])] = instruction_set(args)
    return sets


@functools.cache
def built_modules(
    directory: str,
    configuration: str,
    first: str | None = None,
    instructions: str | None = None,
) -> list[str]:
    """Every module built under @p directory for @p configuration, one of each name, as the `-fmodule-file=NAME=PATH`
    arguments of the module maps there whose PATH the build has made: a file that borrows an entry may import any of
    them. A map exists before its module does (a synthesized target's own map names its BMI before anything builds it),
    so a module not yet made gives way to the next map's copy. The maps under @p first (the entry's target's) name
    theirs first; then, where @p instructions names the entry's instruction set, the maps its database compiles in that
    set, those it names no set for (a synthesized BMI's own), and last those in the other set (a target built in ARM
    mode on the Thumb device gets its own synthesized BMI of each module it imports, which a Thumb compile refuses to
    load); each in path order. A target's own interfaces (its CXXModules.json, above the maps CMake writes under
    its units' source paths) count as a map of the target's instruction set: no map names a module none of the target's units imports, so only the target's list finds its own BMI of it.
    A build tree nested in @p directory (a directory holding its own CMakeCache.txt) lends none: its maps name paths
    from its own top."""
    found: dict[str, str] = {}
    top = Path(directory)
    sources = sorted([*top.rglob("*.modmap"), *top.rglob("CXXModules.json")])
    sets = map_instruction_sets(directory) if instructions is not None else {}
    # Each directory holding a map, at any depth, with the set of the first map under it: a target's list takes the
    # set of the maps under its directory in one lookup, where a scan of every map per list takes minutes on the
    # device tree.
    under: dict[Path, str | None] = {}
    for map_path, map_set in sets.items():
        for parent in map_path.parents:
            under.setdefault(parent, map_set)

    def instruction_set_of(source: Path) -> str | None | bool:
        """The set @p source is written for; False where no entry names it (a synthesized BMI's own map)."""
        if source.suffix == ".modmap":
            return sets.get(source, False)
        return under.get(source.parent, False)

    def rank(source: Path) -> int:
        found_set = instruction_set_of(source)
        if found_set is False:
            return 1
        return 0 if found_set == instructions else 2

    sources.sort(key=lambda m: (first is None or Path(first) not in m.parents, rank(m)))
    for source in sources:
        if configuration not in source.parts:
            continue
        if any(
            (parent / "CMakeCache.txt").exists()
            for parent in source.parents
            if parent != top and top in parent.parents
        ):
            continue
        if source.suffix == ".modmap":
            args = [
                arg
                for line in source.read_text().splitlines()
                for arg in shlex.split(line)
            ]
        else:
            modules = json.loads(source.read_text()).get("modules", {})
            args = [
                f"-fmodule-file={name}={os.path.relpath(module['bmi'], top)}"
                for name, module in modules.items()
            ]
        for arg in args:
            if (
                arg.startswith("-fmodule-file=")
                and (top / arg.split("=", 2)[2]).exists()
            ):
                found.setdefault(module_name(arg), arg)
    return list(found.values())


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


def compile_args(entry: dict) -> list[str]:
    """@p entry's compiler arguments without the compiler, the input, the output and the flags clang's front end
    refuses: its module map where the build has written it, else every module its configuration built
    (borrowed_flags), so a file judged with it may import any of them."""
    if map_built(entry):
        return compile_flags(entry, keep_module_map=True)
    return borrowed_flags(entry, entry["file"].endswith(".c"))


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
    """The clang-tidy to run: the one installed beside @p compiler, where it is or where its links lead (clang-tidy-23
    beside clang++-23, else clang-tidy); else $CLANG_TIDY if set (for a compiler installed without one); else the one
    on PATH.

    clang-tidy reads the module interfaces the compiler built (BMIs), which only a clang-tidy of the same LLVM build
    can be relied on to read.
    """
    if compiler:
        found = shutil.which(compiler) or compiler
        places = [Path(found), Path(found).resolve()]
        for place in places:
            suffix = place.name.removeprefix("clang++").removeprefix("clang")
            for name in dict.fromkeys((f"clang-tidy{suffix}", "clang-tidy")):
                candidate = place.parent / name
                if candidate.is_file():
                    return str(candidate)
    return env.get("CLANG_TIDY") or on_path or "clang-tidy"


@functools.cache
def _tidy_for_compiler(compiler: str | None) -> str:
    return find_tidy(dict(os.environ), compiler, shutil.which("clang-tidy"))


def tidy_for(entry: dict) -> str:
    """The clang-tidy that judges @p entry: find_tidy() for the compiler it runs, so each build tree is judged by the
    clang-tidy of its own compiler."""
    return _tidy_for_compiler(compiler_of([entry]))


def version_problem(tidy: str, compiler: str | None) -> str | None:
    """Why @p tidy cannot check this build, or None: it must be at least TIDY_MIN_MAJOR and at @p compiler's exact
    version."""
    version = tidy_version(tidy)
    if not version:
        return f"clang-tidy {TIDY_MIN_MAJOR} or newer is required (not found: {tidy})"
    if int(version.split(".")[0]) < TIDY_MIN_MAJOR:
        return f"clang-tidy {TIDY_MIN_MAJOR} or newer is required (found {version}: {tidy})"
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


INCLUDE_CHECK = "misc-include-cleaner"
# The shared passes, under the id of the staged tree they judged (shared_pass()).
TIDY_CACHE = REPO / "build" / "tidy-cache"


@dataclass(frozen=True)
class Pass:
    """One clang-tidy run's diagnostics and exported fixes."""

    output: str
    fixes: str


def shared_command(
    binary: str,
    repo: Path,
    rel_path: str,
    flags: list[str],
    language: str,
    ignore_headers: tuple[str, ...],
    fixes: Path,
    full: bool,
) -> list[str]:
    """The clang-tidy command of shared_pass(). @p full: the directory's .clang-tidy with the shape checks and the
    include check added, for a file the clang-tidy and shape gates judge too; else the include check alone."""
    absolute = str(repo / rel_path)
    options = {
        "CheckOptions": {f"{INCLUDE_CHECK}.IgnoreHeaders": ";".join(ignore_headers)}
    }
    if full:
        options = {
            "InheritParentConfig": True,
            "Checks": ",".join([*SHAPE_CHECKS, INCLUDE_CHECK]),
            **options,
        }
    command = [binary, "--quiet"]
    if not full:
        command.append(f"--checks=-*,{INCLUDE_CHECK}")
    command += [
        f"--config={json.dumps(options)}",
        f"--header-filter=^{re.escape(absolute)}$",
        "--extra-arg=-ferror-limit=0",
        f"--export-fixes={fixes}",
        absolute,
        "--",
    ]
    if Path(rel_path).suffix in HEADER_SUFFIXES:
        command += ["-x", f"{language}-header"]
    return command + flags


@functools.cache
def staged_tree() -> str | None:
    """The id of the tree the index holds (`git write-tree`) when the working tree's tracked files match it, as they do
    in a commit hook, which sets the rest aside; else None, and nothing is cached."""
    env = dict(os.environ)
    clean = subprocess.run(["git", "diff", "--quiet"], cwd=REPO, env=env, check=False)
    if clean.returncode != 0:
        return None
    tree = subprocess.run(
        ["git", "write-tree"],
        cwd=REPO,
        env=env,
        capture_output=True,
        text=True,
        check=False,
    )
    return tree.stdout.strip() if tree.returncode == 0 else None


def shared_pass(
    repo: Path,
    rel_path: str,
    directory: str,
    flags: list[str],
    language: str,
    ignore_headers: tuple[str, ...],
    binary: str,
    full: bool,
    tree: str | None = None,
    cache: Path = TIDY_CACHE,
    run=subprocess.run,
) -> Pass:
    """One clang-tidy run over @p rel_path (shared_command()) that the clang-tidy, shape and includes gates each read
    their own findings from: kept under @p cache for @p tree (the staged tree's id, staged_tree()), so a file is parsed
    once a commit for the three, not once a gate. With no @p tree it runs every time."""
    with tempfile.TemporaryDirectory() as scratch:
        fixes = Path(scratch) / "fixes.yaml"
        command = shared_command(
            binary, repo, rel_path, flags, language, ignore_headers, fixes, full
        )
        key = None
        if tree is not None:
            identity = [a for a in command if not a.startswith("--export-fixes=")]
            key = (
                cache
                / tree
                / (
                    hashlib.sha256(
                        json.dumps([directory, identity]).encode()
                    ).hexdigest()
                    + ".json"
                )
            )
            if key.exists():
                stored = json.loads(key.read_text())
                return Pass(stored["output"], stored["fixes"])
        result = run(
            command,
            cwd=directory,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
        found = Pass(
            result.stdout + result.stderr, fixes.read_text() if fixes.exists() else ""
        )
    if key is not None:
        key.parent.mkdir(parents=True, exist_ok=True)
        partial = key.with_suffix(f".{os.getpid()}.{threading.get_ident()}")
        partial.write_text(json.dumps({"output": found.output, "fixes": found.fixes}))
        partial.replace(key)
        _prune(cache, tree)
    return found


def _prune(cache: Path, tree: str) -> None:
    """Drop the passes of other staged trees a day old."""
    now = time.time()
    for other in cache.iterdir() if cache.is_dir() else []:
        if (
            other.name != tree
            and other.is_dir()
            and now - other.stat().st_mtime > 86400
        ):
            shutil.rmtree(other, ignore_errors=True)


def general_findings(
    found: list[Finding], line_ranges: list[list[int]] | None
) -> list[Finding]:
    """The clang-tidy gate's share of a shared pass's @p found: no shape check (the shape gate's) and no include check
    (the includes gate's), on @p line_ranges' lines when given."""

    def general(check: str) -> bool:
        return all(
            shape_check_of(name) is None and name != INCLUDE_CHECK
            for name in check.split(",")
        )

    return [
        f
        for f in found
        if general(f.check)
        and (line_ranges is None or any(a <= f.line <= b for a, b in line_ranges))
    ]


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
