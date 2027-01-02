#! /usr/bin/env python3
"""clang-tidy on the lines a branch changes, as CI's clang-tidy review checks them."""

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from functools import partial
from pathlib import Path

import util

CI_VERSION = 19
SOURCE_SUFFIXES = (".c", ".cpp", ".cc", ".cxx")
HEADER_SUFFIXES = (".h", ".hpp", ".hh", ".hxx")
# GCC flags clang doesn't know, which CI takes out of the firmware's commands too.
GCC_ONLY_FLAGS = (
    "-mthumb-interwork",
    "-fdevirtualize-at-ltrans",
    "-fuse-linker-plugin",
)
DIAGNOSTIC = re.compile(r"^(.+?):(\d+):(\d+): (warning|error): .*\[[^\]]+\]$")
NOTE = re.compile(r"^(.+?):(\d+):(\d+): note: ")
LOCATION = re.compile(r"^(.+?):(\d+):(\d+): ")


def argparser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="tidy",
        description="Run clang-tidy on the lines this branch changes since main, as CI's clang-tidy review does",
    )
    parser.group = "Development"
    parser.add_argument(
        "-b",
        "--base",
        help="the branch or commit to compare against (default: where HEAD left upstream/main, origin/main or main)",
    )
    parser.add_argument(
        "files",
        nargs="*",
        help="check only these of the changed files",
    )
    return parser


def find_clang_tidy() -> str | None:
    for name in (f"clang-tidy-{CI_VERSION}", "clang-tidy"):
        found = shutil.which(name)
        if found:
            return found
    # Homebrew doesn't put LLVM on the PATH.
    for prefix in (
        f"/opt/homebrew/opt/llvm@{CI_VERSION}",
        "/opt/homebrew/opt/llvm",
        "/usr/local/opt/llvm",
    ):
        candidate = Path(prefix) / "bin" / "clang-tidy"
        if candidate.is_file():
            return str(candidate)
    return None


def major_version(clang_tidy: str) -> int | None:
    match = re.search(r"version (\d+)", util.run_get_output([clang_tidy, "--version"]))
    return int(match.group(1)) if match else None


def base_commit(base: str | None) -> str | None:
    candidates = [base] if base else ["upstream/main", "origin/main", "main"]
    for ref in candidates:
        commit = util.run_get_output(["git", "merge-base", "HEAD", ref])
        if commit:
            return commit
    return None


def changed_lines(base: str) -> dict[Path, list[tuple[int, int]]]:
    """The lines the working tree changes since base, file by file."""
    diff = util.run_get_output(
        ["git", "diff", "-U0", "--no-color", base, "--", "src", "tests"]
    )
    changes: dict[Path, list[tuple[int, int]]] = {}
    current = None
    for line in diff.splitlines():
        if line.startswith("+++ "):
            name = line[4:]
            current = Path(name[2:]).resolve() if name.startswith("b/") else None
            continue
        hunk = re.match(r"@@ -\S+ \+(\d+)(?:,(\d+))? @@", line)
        if (
            hunk
            and current is not None
            and current.suffix in SOURCE_SUFFIXES + HEADER_SUFFIXES
        ):
            start, count = int(hunk.group(1)), int(hunk.group(2) or 1)
            if count:
                changes.setdefault(current, []).append((start, start + count - 1))
    return changes


def arm_system_includes(root: Path) -> list[str]:
    """The ARM compiler's own include folders, which clang needs to read the firmware's sources."""
    compilers = sorted(
        (root / "toolchain").glob("current/arm-none-eabi-gcc/bin/arm-none-eabi-g++*")
    )
    if not compilers:
        return []
    output = subprocess.run(
        [
            str(compilers[0]),
            "-mcpu=cortex-a9",
            "-mfpu=neon",
            "-mfloat-abi=hard",
            "-E",
            "-x",
            "c++",
            "-",
            "-v",
        ],
        input="",
        capture_output=True,
        text=True,
        check=False,
    ).stderr
    inside = False
    includes = []
    for line in output.splitlines():
        if line.startswith("#include <...> search starts here:"):
            inside = True
        elif line.startswith("End of search list."):
            inside = False
        elif inside:
            includes.append(f"-isystem{line.strip()}")
    return includes


def clang_resource_includes(clang_tidy: str) -> list[str]:
    """Clang's own headers, for its ARM intrinsics: GCC's use builtins clang doesn't have."""
    folder = Path(clang_tidy).parent
    for name in (f"clang-{CI_VERSION}", "clang"):
        clang = shutil.which(name, path=str(folder)) or shutil.which(name)
        if clang:
            resource = util.run_get_output([clang, "-print-resource-dir"])
            if resource:
                return [f"-isystem{resource}/include"]
    return []


def arguments_of(entry: dict) -> list[str]:
    return entry.get("arguments") or shlex.split(entry["command"])


def make_database(root: Path, clang_tidy: str) -> Path | None:
    """The firmware's commands, as CI adjusts them for clang, with the tests' own commands."""
    firmware = root / "build" / "compile_commands.json"
    tests = root / "build" / "tests" / "compile_commands.json"
    if not firmware.is_file():
        print("Configuring the firmware build for its compile commands")
        if util.run([sys.executable, str(root / "dbt.py"), "configure"]) != 0:
            return None
    if not tests.is_file():
        print("Configuring the tests build for its compile commands")
        configure = [
            "cmake",
            "-S",
            "tests",
            "-B",
            "build/tests",
            "-G",
            "Ninja Multi-Config",
        ]
        if util.run(configure) != 0:
            return None

    system = clang_resource_includes(clang_tidy) + arm_system_includes(root)
    entries: dict[str, dict] = {}
    for entry in json.loads(firmware.read_text()):
        arguments = [a for a in arguments_of(entry) if a not in GCC_ONLY_FLAGS]
        if "arm-none-eabi" in arguments[0]:
            arguments += system + ["--no-standard-includes"]
        entries[str(Path(entry["directory"], entry["file"]).resolve())] = {
            "directory": entry["directory"],
            "file": entry["file"],
            "arguments": arguments,
        }
    # The tests' own files take their commands from the tests build; the firmware's sources keep their ARM commands.
    tests_folder = (root / "tests").resolve()
    if tests.is_file():
        for entry in json.loads(tests.read_text()):
            path = Path(entry["directory"], entry["file"]).resolve()
            if path.is_relative_to(tests_folder):
                entries[str(path)] = entry

    database = root / "build" / "tidy"
    database.mkdir(parents=True, exist_ok=True)
    (database / "compile_commands.json").write_text(
        json.dumps(list(entries.values()), indent=1)
    )
    return database


INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.MULTILINE)


def include_dirs(arguments: list[str], directory: str) -> list[Path]:
    """The folders a compile command searches for includes, in its order."""
    dirs = []
    i = 0
    while i < len(arguments):
        argument = arguments[i]
        for flag in ("-I", "-isystem", "-iquote"):
            if argument == flag and i + 1 < len(arguments):
                dirs.append(Path(directory, arguments[i + 1]))
                i += 1
                break
            if argument.startswith(flag) and len(argument) > len(flag):
                dirs.append(Path(directory, argument[len(flag) :]))
                break
        i += 1
    return dirs


def includes(file: Path, header: Path, dirs: list[Path]) -> bool:
    """Whether @p file includes @p header, found as the compiler finds it: beside the file for a quoted include, then
    in the command's folders, the first which has it."""
    try:
        text = file.read_text(errors="ignore")
    except OSError:
        return False
    if header.name not in text:
        return False
    for quote, name in INCLUDE.findall(text):
        if Path(name).name != header.name:
            continue
        candidates = ([file.parent] if quote == '"' else []) + dirs
        for folder in candidates:
            found = folder / name
            if found.is_file():
                if found.resolve() == header:
                    return True
                break
    return False


class Units:
    """Each source file the database compiles, with the entry clang-tidy checks it through: its own, or the unity
    file which includes it (a CMake unity build compiles a folder's sources together, as src/dsp's does)."""

    def __init__(self, entries: list[dict], root: Path):
        self.root = root
        self.entry_of: dict[Path, Path] = {}
        self.dirs_of: dict[Path, list[Path]] = {}
        self.headers: list[Path] = []
        unity = []
        for entry in entries:
            path = Path(entry["directory"], entry["file"]).resolve()
            dirs = include_dirs(arguments_of(entry), entry["directory"])
            if path.parent.name == "Unity":
                unity.append((path, dirs))
            else:
                self.entry_of[path] = path
                self.dirs_of[path] = dirs
        for path, dirs in unity:
            for _, included in INCLUDE.findall(path.read_text(errors="ignore")):
                source = Path(included).resolve()
                if source not in self.entry_of:
                    self.entry_of[source] = path
                    self.dirs_of[source] = dirs
        self.all_dirs = list(
            dict.fromkeys(d for dirs in self.dirs_of.values() for d in dirs)
        )

    def including(self, header: Path, prefer: list[Path]) -> Path | None:
        """The entry to check @p header's changed lines through: one compiling a source which includes it, the
        changed sources first, then the tests'; or a source which includes it through other headers."""
        sources = sorted(
            self.entry_of, key=lambda p: (p not in prefer, "/tests/" not in str(p))
        )
        seen: set[Path] = set()
        wanted = [header]
        for _ in range(4):  # through up to three other headers
            for source in sources:
                if any(includes(source, h, self.dirs_of[source]) for h in wanted):
                    return self.entry_of[source]
            seen.update(wanted)
            wanted = [
                h
                for h in self.all_headers()
                if h not in seen and any(includes(h, w, self.all_dirs) for w in wanted)
            ]
            if not wanted:
                break
        return None

    def all_headers(self) -> list[Path]:
        if not self.headers:
            for folder in ("src", "tests"):
                self.headers += [
                    p.resolve()
                    for p in (self.root / folder).rglob("*")
                    if p.suffix in HEADER_SUFFIXES
                ]
        return self.headers


def run_clang_tidy(clang_tidy: str, database: Path, source: Path) -> str:
    result = subprocess.run(
        [clang_tidy, "--quiet", "-p", str(database), str(source)],
        capture_output=True,
        text=True,
        check=False,
    )
    return result.stdout


def relative(line: str, root: Path) -> str:
    """line, with the path it starts with made relative to the repo's root."""
    location = LOCATION.match(line)
    if location is None:
        return line
    path = Path(location.group(1)).resolve()
    if not path.is_relative_to(root):
        return line
    return str(path.relative_to(root)) + line[len(location.group(1)) :]


def findings_in(
    output: str, changes: dict[Path, list[tuple[int, int]]], root: Path
) -> list[str]:
    """The diagnostics on changed lines, each with its notes and the source lines clang-tidy shows with it."""
    findings = []
    block: list[str] | None = None
    for line in output.splitlines():
        diagnostic = DIAGNOSTIC.match(line)
        if diagnostic:
            if block:
                findings.append("\n".join(block))
            path = Path(diagnostic.group(1)).resolve()
            number = int(diagnostic.group(2))
            on_changed_line = any(
                start <= number <= end for start, end in changes.get(path, [])
            )
            block = [relative(line, root)] if on_changed_line else None
        elif (
            block is not None
            and not NOTE.match(line)
            and re.match(r"^\S+:\d+:\d+: ", line)
        ):
            findings.append("\n".join(block))
            block = None
        elif block is not None:
            block.append(relative(line, root))
    if block:
        findings.append("\n".join(block))
    return findings


def main() -> int:
    args = argparser().parse_args()
    root = util.get_git_root().resolve()
    os.chdir(root)

    clang_tidy = find_clang_tidy()
    if clang_tidy is None:
        print(
            f"clang-tidy isn't installed. CI uses clang-tidy {CI_VERSION}: install it with your package manager"
        )
        print(
            f"(apt install clang-tidy-{CI_VERSION}, brew install llvm@{CI_VERSION}) and run this again."
        )
        return 1
    version = major_version(clang_tidy)
    if version != CI_VERSION:
        print(
            f"Note: this is clang-tidy {version}, CI's is {CI_VERSION}, so a few findings may differ from CI's."
        )

    base = base_commit(args.base)
    if base is None:
        print(
            "Couldn't find main to compare against: name a branch or commit with --base"
        )
        return 1
    changes = changed_lines(base)
    if args.files:
        wanted = {Path(f).resolve() for f in args.files}
        changes = {path: lines for path, lines in changes.items() if path in wanted}
    if not changes:
        print("No changed C or C++ lines to check")
        return 0

    database = make_database(root, clang_tidy)
    if database is None:
        return 1
    units = Units(json.loads((database / "compile_commands.json").read_text()), root)

    # What to run clang-tidy on: each changed source's entry, and an entry for each changed header
    targets: list[Path] = []
    unchecked = []
    changed_sources = [p for p in changes if p.suffix in SOURCE_SUFFIXES]
    for path in changes:
        if path.suffix in SOURCE_SUFFIXES:
            entry = units.entry_of.get(path)
        else:
            entry = units.including(path, changed_sources)
        if entry is None:
            unchecked.append(path)
        elif entry not in targets:
            targets.append(entry)

    print(
        f"Checking the lines changed since {base[:10]} in {len(changes)} files, through {len(targets)} sources"
    )
    outputs = util.do_parallel_progressbar(
        partial(run_clang_tidy, clang_tidy, database), targets, "clang-tidy: "
    )

    findings = []
    for output in outputs:
        for finding in findings_in(output, changes, root):
            if finding not in findings:
                findings.append(finding)

    for finding in findings:
        print(finding)
    if findings:
        print(
            f"\n{len(findings)} findings on changed lines. See docs/CONTRIBUTING.md for which to fix."
        )
    else:
        print("No findings on the lines checked")

    if unchecked:
        print(
            f"\nNOT CHECKED: {len(unchecked)} changed files, which no build here compiles:"
        )
        for path in unchecked:
            print(f"  {path.relative_to(root)}")
        print(
            "The tests built on the firmware, and the 32-bit ones, build only on Linux: run ./dbt tidy there for\n"
            "them (or leave them to CI's review)."
        )
    return 1 if findings or unchecked else 0


if __name__ == "__main__":
    sys.exit(main())
