"""What a scenario gate reaches of the C and C++ source, measured by coverage, and tests/reach.toml, its record.

A gate reaches every file with an executed line, and every file a translation unit with an executed line depends on:
its headers (ninja's dependency records) and the modules it imports, transitively (the scanner's .ddi files), so a
constant or a declaration counts though coverage reports no line for it. A file newer than the record is in no
record, so --since reaches the gates through their areas for it. See tests/README.md, Selecting by change, and
test_reach.py.
"""

import json
import posixpath
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath

import tomllib

RECORD = Path("tests") / "reach.toml"
CPP_SUFFIXES = (".c", ".cc", ".cpp", ".cppm", ".h", ".hpp", ".inc")
# A translation unit's own file: an object depends on one of these, its source; every other dependency is included.
SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".cppm")


def recordable(entries: list) -> list:
    """The entries a record is made for: the gates that run golden_vt_render, up to the nightly tier. A variant copy
    takes its base's record."""
    return [
        h
        for h in entries
        if "golden-vt-render" in h.builds
        and h.tier in ("pr", "nightly")
        and not h.variant_of
    ]


def problems(record: "Reach", entries: list) -> list[str]:
    """What is wrong with `record` against the registry's `entries`: a gate that is gone or not recordable."""
    names = {h.name for h in entries}
    able = {h.name for h in recordable(entries)}
    return [
        f"{RECORD}: '{g}' is no registry entry"
        if g not in names
        else f"{RECORD}: '{g}' does not run golden_vt_render up to the nightly tier"
        for g in sorted(record.gates)
        if g not in able
    ]


def unrecorded(record: "Reach", entries: list) -> list[str]:
    """The recordable gates `record` has no record for: they are selected by their areas."""
    return [h.name for h in recordable(entries) if h.name not in record.gates]


def is_cpp(path: str) -> bool:
    """Whether a coverage record can speak for repository path `path`: a C or C++ source or header."""
    return path.endswith(CPP_SUFFIXES)


def _in_repo(path: str, root: Path, tree: Path) -> str | None:
    """`path` as a repository path; None outside the repository or inside its build/ trees. A relative path is read from
    build tree `tree`, as the compile cache's relative-path launcher and llvm-cov leave it."""
    try:
        rel = PurePosixPath(
            posixpath.normpath(posixpath.join(str(tree), path))
        ).relative_to(PurePosixPath(str(root)))
    except ValueError:
        return None
    return None if rel.parts[:1] == ("build",) else str(rel)


def executed_files(export: dict, root: Path, tree: Path) -> set[str]:
    """The repository files of an `llvm-cov export -summary-only` report of build tree `tree`'s binary with at least
    one covered line."""
    return {
        rel
        for data in export["data"]
        for f in data["files"]
        if f["summary"]["lines"]["covered"] > 0
        and (rel := _in_repo(f["filename"], root, tree)) is not None
    }


@dataclass
class Objects:
    """A build tree's objects: each one's dependencies (repository files), the modules it imports, and which object
    provides each module."""

    deps: dict[str, list[str]] = field(default_factory=dict)
    sources: dict[str, str] = field(default_factory=dict)
    requires: dict[str, list[str]] = field(default_factory=dict)
    providers: dict[str, str] = field(default_factory=dict)

    @classmethod
    def parse(
        cls, deps_text: str, ddis: list[dict], root: Path, tree: Path
    ) -> "Objects":
        """From build tree `tree`'s `ninja -t deps` output and its parsed .ddi files. An object's source is the one
        repository dependency with a source's suffix; an object with none (only headers) has no source. ValueError for
        an object built from more than one repository source (a unity batch): coverage can't say which of them a gate
        needs, and crediting them all with the first one's reach is a guess."""
        objects = cls()
        current = None
        for line in deps_text.splitlines():
            if line and not line[0].isspace():
                target = line.split(": #deps", 1)[0]
                current = target if target.endswith(".o") else None
                if current is not None:
                    objects.deps[current] = []
            elif line.strip() and current is not None:
                dep = line.strip()
                rel = _in_repo(dep, root, tree)
                if rel is not None:
                    objects.deps[current].append(rel)
        for obj, deps in objects.deps.items():
            own = list(dict.fromkeys(d for d in deps if d.endswith(SOURCE_SUFFIXES)))
            if len(own) > 1:
                raise ValueError(
                    f"{obj} is built from {len(own)} sources ({', '.join(own)}): reach needs one source an object, "
                    "so the coverage tree must build without unity batches"
                )
            if own:
                objects.sources[obj] = own[0]
        for ddi in ddis:
            for rule in ddi.get("rules", []):
                out = rule["primary-output"]
                objects.requires[out] = [
                    r["logical-name"] for r in rule.get("requires", [])
                ]
                # A module CMake compiles again for importers with other flags is a BMI alone, with no object and
                # so no dependencies: the module's own object stays its provider.
                for p in rule.get("provides", []):
                    if out.endswith(".o") or p["logical-name"] not in objects.providers:
                        objects.providers[p["logical-name"]] = out
        return objects

    def unit_reach(self, obj: str) -> set[str]:
        """The repository files translation unit `obj` depends on: its headers, and every module it imports with
        everything that module's unit depends on."""
        reached: set[str] = set()
        seen: set[str] = set()
        todo = [obj]
        while todo:
            o = todo.pop()
            if o in seen:
                continue
            seen.add(o)
            reached.update(self.deps.get(o, []))
            todo += [
                self.providers[m]
                for m in self.requires.get(o, [])
                if m in self.providers
            ]
        return reached

    def gate_reach(self, executed: set[str]) -> set[str]:
        """What a gate whose executed files are `executed` reaches: those files and every executed unit's reach."""
        reached = set(executed)
        for obj, source in self.sources.items():
            if source in executed:
                reached |= self.unit_reach(obj)
        return reached


def read_objects(tree: Path, deps_text: str, root: Path) -> Objects:
    """The objects of build tree `tree`, from its `ninja -t deps` output and its .ddi files."""
    ddis = [json.loads(p.read_text()) for p in sorted(tree.rglob("*.ddi"))]
    return Objects.parse(deps_text, ddis, root, tree)


@dataclass
class Reach:
    """tests/reach.toml: the commit it was recorded at, the gates recorded, and for each file the gates that reach it.
    Kept by file, not by gate: most files are reached by all or most gates, so a line per file naming the gates (or
    the shorter complement) is a few thousand lines where a list per gate is a hundred thousand."""

    commit: str
    gates: list[str]
    reached: dict[str, frozenset[str]]

    @classmethod
    def of(cls, commit: str, by_gate: dict[str, set[str]]) -> "Reach":
        reached: dict[str, set[str]] = {}
        for gate, files in by_gate.items():
            for f in files:
                reached.setdefault(f, set()).add(gate)
        return cls(
            commit, sorted(by_gate), {f: frozenset(g) for f, g in reached.items()}
        )

    def by_gate(self) -> dict[str, set[str]]:
        out: dict[str, set[str]] = {g: set() for g in self.gates}
        for f, gates in self.reached.items():
            for g in gates:
                out[g].add(f)
        return out

    def files(self, gate: str) -> set[str]:
        """Every file `gate` reaches."""
        return {f for f, gates in self.reached.items() if gate in gates}

    def updated(
        self, commit: str, by_gate: dict[str, set[str]], dropped: set[str] = frozenset()
    ) -> "Reach":
        """This record with the gates of `by_gate` re-recorded and the gates of `dropped` removed."""
        kept = {g: f for g, f in self.by_gate().items() if g not in dropped}
        return Reach.of(commit, kept | by_gate)


def loads(text: str) -> Reach:
    raw = tomllib.loads(text)
    gates = list(raw["gates"])
    every = frozenset(gates)
    reached = {}
    for f, who in raw.get("files", {}).items():
        if who == "all":
            reached[f] = every
        elif isinstance(who, dict):
            reached[f] = every - frozenset(who["except"])
        else:
            reached[f] = frozenset(who)
    return Reach(raw["commit"], gates, reached)


def load(root: Path) -> Reach | None:
    """`root`'s tests/reach.toml, or None when there is none."""
    path = root / RECORD
    return loads(path.read_text()) if path.is_file() else None


def _names(gates) -> str:
    return "[" + ", ".join(f'"{g}"' for g in sorted(gates)) + "]"


def dumps(reach: Reach) -> str:
    every = frozenset(reach.gates)
    lines = [
        "# Generated by ./dbt test --record-reach: the C and C++ files each golden_vt_render gate reaches. Not edited by",
        '# hand. A file names the gates that reach it, "all", or every gate but those under `except`.',
        "# tests/README.md, Selecting by change, says when it is re-recorded.",
        f'commit = "{reach.commit}"',
        f"gates = {_names(reach.gates)}",
        "",
        "[files]",
    ]
    for f in sorted(reach.reached):
        gates = reach.reached[f]
        if gates == every:
            who = '"all"'
        elif len(every - gates) < len(gates):
            who = f"{{ except = {_names(every - gates)} }}"
        else:
            who = _names(gates)
        lines.append(f'"{f}" = {who}')
    return "\n".join(lines) + "\n"


def measure(
    binary: Path,
    profiles: Path,
    objects: "Objects",
    root: Path,
    tree: Path,
    profdata: str,
    llvm_cov: str,
    run,
) -> list[str]:
    """The C and C++ files a gate reaches, from the profiles under `profiles` of its runs of `binary`, built in `tree`.
    `run` runs a command and returns its stdout (subprocess, in use)."""
    raws = sorted(str(p) for p in profiles.rglob("*.profraw"))
    if not raws:
        raise ValueError(f"no profiles under {profiles}")
    merged = profiles / "merged.profdata"
    run([profdata, "merge", "-sparse", "-o", str(merged), *raws])
    export = json.loads(
        run(
            [
                llvm_cov,
                "export",
                "-summary-only",
                f"-instr-profile={merged}",
                str(binary),
            ]
        )
    )
    reached = objects.gate_reach(executed_files(export, root, tree))
    return {p for p in reached if is_cpp(p)}
