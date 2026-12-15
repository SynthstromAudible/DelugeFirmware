"""Source coverage of the host app by profile: the profiles, and the report behind scripts/tasks/source_coverage.sh.

A profile (scripts/tasks/coverage_profiles/<name>.py) names the question: SCOPE, the files and functions reported;
POOLS, the profile pools reported, each on its own; and run(binary, out), which plays the runs that count against the
instrumented golden_vt_render, each into out/profraw/<pool>/. Coverage shows what ran, never that its effect was
compared with anything: a profile's runs decide what a count means.

source_coverage.py profiles
    Prints the known profiles, one a line.
source_coverage.py files <profile>
    Prints the repo-relative source files the profile reports, one a line.
source_coverage.py pools <profile>
    Prints the pools the profile reports, one a line.
source_coverage.py cargo-build
    Prints, one argument a line, the cargo command golden_vt_render is built with (scripts/tasks/test_builds.py), so the
    coverage trees build as the test trees do.
source_coverage.py run <profile> <golden_vt_render> <out-dir>
    Plays the profile's runs. Exits 1 if one failed.
source_coverage.py report <profile> <export.json>
    Prints, as Markdown, the line and branch coverage of every function the profile's SCOPE selects, and every branch
    side no run took.
"""

import importlib
import json
import pkgutil
import re
import subprocess
import sys
from pathlib import Path
from types import ModuleType

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts/tasks"))

import coverage_profiles

# A profile's scope: each repo-relative file reported, with None for every function of it, else the prefixes of the
# demangled names of the functions reported.
Scope = dict[str, tuple[str, ...] | None]


def profiles() -> list[str]:
    return sorted(m.name for m in pkgutil.iter_modules(coverage_profiles.__path__))


def load_profile(name: str) -> ModuleType:
    """The profile module @p name; ValueError naming the known profiles if there is none."""
    known = profiles()
    if name not in known:
        raise ValueError(
            f"no coverage profile {name!r}; the profiles are {', '.join(known)}"
        )
    return importlib.import_module(f"coverage_profiles.{name}")


def _short(name: str) -> str:
    """@p name without its parameters; a lambda keeps the name of the function it is in."""
    name = name.replace("(anonymous namespace)::", "")
    outer = re.sub(r"\(.*", "", name)
    return f"{outer} (lambda)" if "::$_" in name else outer


def _selected(scope: Scope, path: str, name: str) -> bool:
    if path not in scope:
        return False
    prefixes = scope[path]
    return prefixes is None or any(name.startswith(prefix) for prefix in prefixes)


def _repo_path(path: str) -> str:
    """@p path, an absolute source path from the coverage mapping, relative to the repository."""
    return str(Path(path).resolve().relative_to(ROOT))


def _shown(show: Path):
    """The executable lines' counts in llvm-cov show's text output under @p show, by source line, per file."""
    cache: dict[str, dict[int, str]] = {}

    def counts(path: str) -> dict[int, str]:
        if path not in cache:
            shown_file = next(show.rglob(f"{path}.txt"), None)
            if shown_file is None:
                raise FileNotFoundError(
                    f"llvm-cov show wrote no {path}.txt under {show}: is {path} in the binary's coverage mapping?"
                )
            text = shown_file.read_text()
            cache[path] = {}
            for line in text.split("\n"):
                m = re.match(r"^ *(\d+)\| *([0-9.]+[kMGE]?)\|", line)
                if m:
                    cache[path][int(m.group(1))] = m.group(2)
        return cache[path]

    return counts


def report(scope: Scope, export: Path) -> int:
    """Prints, as Markdown, the line and branch coverage of every function @p scope selects in @p export (llvm-cov
    export's JSON, with llvm-cov show's text output beside it in show/), and every branch side no run took."""
    shown = _shown(export.parent / "show")
    functions = json.loads(export.read_text())["data"][0]["functions"]
    mangled = [f["name"] for f in functions]
    demangled = subprocess.run(
        ["llvm-cxxfilt"],
        input="\n".join(mangled),
        capture_output=True,
        text=True,
        check=True,
    ).stdout.split("\n")
    sources: dict[str, list[str]] = {}
    picked = []
    seen = set()
    for function, name in zip(functions, demangled):
        try:
            path = _repo_path(function["filenames"][0])
        except ValueError:
            continue
        # A static function's name carries its translation unit ("unity_0_cxx.cxx:"); the unity build is not a source.
        name = re.sub(r"^[^ (]*\.cxx:", "", name)
        if not _selected(scope, path, name) or (path, name) in seen:
            continue
        seen.add((path, name))
        # Code regions in the function's own file: [line, col, end line, end col, count, file, expanded file, kind].
        regions = [r for r in function["regions"] if r[5] == 0 and r[7] == 0]
        span = (min(r[0] for r in regions), max(r[2] for r in regions))
        picked.append((path, name, function, span))
    rows = []
    zeros = []
    total_sides = 0
    for path, name, function, (first, last) in picked:
        # A lambda's lines are its own, not also its enclosing function's.
        nested = [
            s
            for p, n, _, s in picked
            if p == path
            and n != name
            and first <= s[0]
            and s[1] <= last
            and s != (first, last)
        ]
        counts = [
            c
            for line, c in shown(path).items()
            if first <= line <= last and not any(a <= line <= b for a, b in nested)
        ]
        lines_run = sum(1 for c in counts if c != "0")
        # Branches: [line, col, end line, end col, true count, false count, file, expanded file, kind].
        branches = [b for b in function["branches"] if b[6] == 0]
        sides = 2 * len(branches)
        total_sides += sides
        sides_run = sum((b[4] > 0) + (b[5] > 0) for b in branches)
        short = _short(name)
        rows.append(
            (path, short, function["count"], lines_run, len(counts), sides_run, sides)
        )
        if path not in sources:
            sources[path] = (ROOT / path).read_text().split("\n")
        for b in branches:
            if b[4] == 0 or b[5] == 0:
                untaken = (
                    "both"
                    if b[4] == 0 and b[5] == 0
                    else ("true" if b[4] == 0 else "false")
                )
                text = sources[path][b[0] - 1].strip()
                zeros.append((path, b[0], b[1], short, untaken, b[4], b[5], text))
    untaken_sides = sum(2 if z[4] == "both" else 1 for z in zeros)
    print("## Functions\n")
    print("| file | function | calls | lines run | branch sides taken |")
    print("|---|---|---|---|---|")
    for path, short, calls, lines_run, lines, sides_run, sides in rows:
        print(
            f"| {path} | {short} | {calls} | {lines_run}/{lines} | {sides_run}/{sides} |"
        )
    print(
        f"\nBranch sides taken: {total_sides - untaken_sides} of {total_sides}; untaken: {untaken_sides}."
    )
    print("\n## Branch sides no run takes\n")
    print("| where | function | side not taken | true / false counts | source |")
    print("|---|---|---|---|---|")
    for path, line, col, short, untaken, t, f, text in sorted(zeros):
        text = text.replace("|", "\\|")
        print(
            f"| {Path(path).name}:{line}:{col} | {short} | {untaken} | {t} / {f} | `{text}` |"
        )
    return 0


def main() -> int:
    args = sys.argv[1:]
    if args == ["profiles"]:
        print("\n".join(profiles()))
        return 0
    if args == ["cargo-build"]:
        import test_builds as tb

        print("\n".join(tb.GOLDEN_CARGO_BUILD))
        return 0
    if len(args) == 2 and args[0] == "files":
        print("\n".join(load_profile(args[1]).SCOPE))
        return 0
    if len(args) == 2 and args[0] == "pools":
        print("\n".join(load_profile(args[1]).POOLS))
        return 0
    if len(args) == 4 and args[0] == "run":
        return load_profile(args[1]).run(Path(args[2]), Path(args[3]))
    if len(args) == 3 and args[0] == "report":
        return report(load_profile(args[1]).SCOPE, Path(args[2]))
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
