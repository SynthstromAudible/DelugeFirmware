"""Every C++ module unit under src/ sits at the path its module's name gives.

`deluge.` is src/ and each further name part is a directory, the layout Rust uses for a module file beside the directory of its submodules:

- a module's interface `deluge.a.b` is src/a/b.cppm;
- its partitions sit in the directory beside it: `deluge.a.b:p.q` is src/a/b/p/q.cppm;
- an implementation unit (`module deluge.a.b;`, a .cpp) is src/a/b.cpp beside the interface, or lies under src/a/b/.

So a module gains its first partition without its interface moving, and a path names its unit's module in one way
only: a directory that holds a module's partitions holds no other module's interface.

Usage:
    scripts/check_module_layout.py    # report every unit out of place; exit 1 if any
"""

from __future__ import annotations

import re
import sys
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PREFIX = "deluge"

IDENTIFIER = r"[A-Za-z_]\w*"
NAME = rf"{IDENTIFIER}(?:\.{IDENTIFIER})*"
# A unit's module declaration: `export module name;`, `module name;`, either with a `:partition`. The global module
# fragment's `module;` and the private one's `module :private;` name no module and do not match.
DECLARATION = re.compile(rf"^\s*(export\s+)?module\s+({NAME})(?:\s*:\s*({NAME}))?\s*;")


@dataclass(frozen=True)
class Unit:
    """One module unit: its file (relative to the repo), and the module it declares."""

    path: Path
    exported: bool
    module: str
    partition: str | None

    @property
    def name(self) -> str:
        return f"{self.module}:{self.partition}" if self.partition else self.module


def declaration(path: Path) -> Unit | None:
    """The module @p path declares, or None for a file that is not a module unit."""
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if match := DECLARATION.match(line):
            exported, module, partition = match.groups()
            return Unit(path, exported is not None, module, partition)
    return None


def module_home(module: str) -> Path | None:
    """The path, without suffix, that module @p module's interface takes; None for a name outside `deluge.`."""
    parts = module.split(".")
    if parts[0] != PREFIX or len(parts) < 2:
        return None
    return Path("src", *parts[1:])


def expected(unit: Unit) -> str | None:
    """Where @p unit belongs, as a sentence's object; None when it is where it belongs."""
    home = module_home(unit.module)
    if home is None:
        return f"a name under `{PREFIX}.`, which is src/"
    if unit.partition is not None:
        want = home.joinpath(*unit.partition.split(".")).with_suffix(".cppm")
        return None if unit.path == want else want.as_posix()
    if unit.exported:
        want = home.with_suffix(".cppm")
        return None if unit.path == want else want.as_posix()
    # An implementation unit of the primary module.
    if unit.path == home.with_suffix(".cpp") or unit.path.is_relative_to(home):
        return None
    return f"{home.with_suffix('.cpp').as_posix()} or a file under {home.as_posix()}/"


def violations(repo: Path, files: list[Path]) -> list[str]:
    """Each unit among @p files (relative to @p repo) that is out of place, as a line to print."""
    found = []
    units = [u for f in files if (u := declaration(repo / f)) is not None]
    units = [
        Unit(u.path.relative_to(repo), u.exported, u.module, u.partition) for u in units
    ]
    for unit in units:
        where = unit.path.as_posix()
        if unit.path.suffix == ".cppm" and not unit.exported and unit.partition is None:
            found.append(
                f"{where}: declares `module {unit.module};`, an implementation unit, which is a .cpp"
            )
            continue
        if unit.path.suffix != ".cppm" and (
            unit.exported or unit.partition is not None
        ):
            found.append(
                f"{where}: declares {unit.name}, an interface or partition, which is a .cppm"
            )
            continue
        if (want := expected(unit)) is not None:
            found.append(f"{where}: declares {unit.name}; it belongs at {want}")
    # A directory beside an interface holds that module's partitions, so no other module's interface lies in it.
    homes = {
        module_home(u.module): u.module
        for u in units
        if u.exported and u.partition is None and module_home(u.module) is not None
    }
    for unit in units:
        if not unit.exported or unit.partition is not None:
            continue
        for ancestor in unit.path.parents:
            if ancestor in homes and homes[ancestor] != unit.module:
                found.append(
                    f"{unit.path.as_posix()}: declares {unit.module} inside {ancestor.as_posix()}/, which holds "
                    f"{homes[ancestor]}'s partitions; make it a partition of {homes[ancestor]} or move it out"
                )
                break
    return sorted(found)


def source_files(repo: Path) -> list[Path]:
    return sorted(
        p.relative_to(repo)
        for p in (repo / "src").rglob("*")
        if p.suffix in {".cpp", ".cppm"} and p.is_file()
    )


def main() -> int:
    found = violations(REPO, source_files(REPO))
    for line in found:
        print(line)
    if found:
        print(
            f"\n{len(found)} module unit(s) out of place: a module `deluge.a.b` is src/a/b.cppm, its partition "
            f"`:p` src/a/b/p.cppm, an implementation unit src/a/b.cpp or under src/a/b/ "
            f"(scripts/check_module_layout.py)",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
