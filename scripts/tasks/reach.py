"""What a scenario gate reaches of the C and C++ source, measured by coverage, and tests/reach.toml, its record.

A gate reaches every file with an executed line, and every file a translation unit with an executed line depends on:
its headers (ninja's dependency records) and the modules it imports, transitively (the scanner's .ddi files), so a
constant or a declaration counts though coverage reports no line for it. A new source file reaches no record, but
it comes with a build-file change, which reaches the gates through their areas. See tests/README.md, Selecting by change, and
test_reach.py.
"""

import json
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath

import tomllib

RECORD = Path("tests") / "reach.toml"
CPP_SUFFIXES = (".c", ".cc", ".cpp", ".cppm", ".h", ".hpp", ".inc")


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


def _in_repo(path: str, root: Path) -> str | None:
    """`path`, absolute, as a repository path; None outside the repository or inside its build/ trees."""
    try:
        rel = PurePosixPath(path).relative_to(PurePosixPath(str(root)))
    except ValueError:
        return None
    return None if rel.parts[:1] == ("build",) else str(rel)


def executed_files(export: dict, root: Path) -> set[str]:
    """The repository files of an `llvm-cov export -summary-only` report with at least one covered line."""
    return {
        rel
        for data in export["data"]
        for f in data["files"]
        if f["summary"]["lines"]["covered"] > 0
        and (rel := _in_repo(f["filename"], root)) is not None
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
    def parse(cls, deps_text: str, ddis: list[dict], root: Path) -> "Objects":
        """From `ninja -t deps` output and the tree's parsed .ddi files. An object's source is its first dependency."""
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
                if not objects.deps[current] and (rel := _in_repo(dep, root)):
                    objects.sources[current] = rel
                if (rel := _in_repo(dep, root)) is not None:
                    objects.deps[current].append(rel)
        for ddi in ddis:
            for rule in ddi.get("rules", []):
                out = rule["primary-output"]
                objects.requires[out] = [
                    r["logical-name"] for r in rule.get("requires", [])
                ]
                for p in rule.get("provides", []):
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
    return Objects.parse(deps_text, ddis, root)


@dataclass
class Reach:
    """tests/reach.toml: the commit it was recorded at, the files every recorded gate reaches (the core: the app's
    boot and the harness), and each gate's files beyond the core. Sorted lists."""

    commit: str
    core: list[str]
    gates: dict[str, list[str]]

    @classmethod
    def of(cls, commit: str, reached: dict[str, set[str]]) -> "Reach":
        core = set.intersection(*reached.values()) if reached else set()
        return cls(
            commit, sorted(core), {g: sorted(f - core) for g, f in reached.items()}
        )

    def files(self, gate: str) -> set[str]:
        """Every file `gate` reaches."""
        return set(self.core) | set(self.gates[gate])

    def updated(self, commit: str, reached: dict[str, set[str]]) -> "Reach":
        """This record with the gates of `reached` re-recorded; the core stays, so a gate that no longer reaches some
        of it is still selected by it."""
        core = set(self.core)
        gates = dict(self.gates) | {g: sorted(f - core) for g, f in reached.items()}
        return Reach(commit, self.core, gates)


def loads(text: str) -> Reach:
    raw = tomllib.loads(text)
    return Reach(
        raw["commit"],
        list(raw.get("core", {}).get("paths", [])),
        {name: list(t["paths"]) for name, t in raw.get("reach", {}).items()},
    )


def load(root: Path) -> Reach | None:
    """`root`'s tests/reach.toml, or None when there is none."""
    path = root / RECORD
    return loads(path.read_text()) if path.is_file() else None


def _paths(header: str, paths: list[str]) -> list[str]:
    return ["", header, "paths = [", *(f'    "{p}",' for p in paths), "]"]


def dumps(reach: Reach) -> str:
    lines = [
        "# Generated by ./dbt test --record-reach: what each golden_vt_render gate reaches. Not edited by hand.",
        "# [core] is what every gate reaches; [reach.<gate>] what that gate reaches beyond it.",
        "# tests/README.md, Selecting by change, says when it is re-recorded.",
        f'commit = "{reach.commit}"',
        *_paths("[core]", reach.core),
    ]
    for name in sorted(reach.gates):
        lines += _paths(f"[reach.{name}]", reach.gates[name])
    return "\n".join(lines) + "\n"


def measure(
    binary: Path,
    profiles: Path,
    objects: "Objects",
    root: Path,
    profdata: str,
    llvm_cov: str,
    run,
) -> list[str]:
    """The C and C++ files a gate reaches, from the profiles under `profiles` of its runs of `binary`. `run` runs a
    command and returns its stdout (subprocess, in use)."""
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
    reached = objects.gate_reach(executed_files(export, root))
    return {p for p in reached if is_cpp(p)}
