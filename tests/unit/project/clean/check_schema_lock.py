#!/usr/bin/env python3
"""The schema-lock gate: the clean format's schema changes only with a schema revision bump and a re-recorded lock.

Builds and runs schema_lock in the host tree and compares its dump with tests/golden/schema/schema.lock.json.
./dbt test --update schema-lock re-records the lock, for a new revision only.

Gate schema-lock:
    the clean format's schema, every record a song or a preset reaches, equals the recorded lock; a change needs a
    schema revision bump and a re-recorded lock, and two records never share a name; a change to a record a plugin
    node reaches (its `nodes` entry) needs that node's version bumped too
"""

import fcntl
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parents[4]
sys.path.insert(0, str(REPO / "scripts" / "tasks"))

import golden_update

LOCK = REPO / "tests" / "golden" / "schema" / "schema.lock.json"
TREE = REPO / "build" / "test-host"
TOOL = TREE / "unit" / "project" / "clean" / "Debug" / "schema_lock"
REVISION = "kSchemaRevision in src/project/clean_codec.h"
RERECORD = "./dbt test --update schema-lock"
NODES = "src/project/schema/plugin_nodes.h"


def dump() -> dict:
    # The gates run side by side and build and read this one tree: the tool is built and copied out in one hold of the
    # tree's build lock, as dbt's builds hold it (scripts/tasks/test_builds.py), and the copy runs without it, so no
    # build relinks what runs and nothing waits for the run.
    with tempfile.TemporaryDirectory() as scratch:
        tool = pathlib.Path(scratch) / TOOL.name
        with open(TREE / ".build.lock", "a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            subprocess.run(
                [
                    "cmake",
                    "--build",
                    str(TREE),
                    "--target",
                    "schema_lock",
                    "--config",
                    "Debug",
                ],
                check=True,
                stdout=subprocess.DEVNULL,
            )
            shutil.copy2(TOOL, tool)
        return json.loads(
            subprocess.run(
                [str(tool)], check=True, capture_output=True, text=True
            ).stdout
        )


def first_change(now: dict, recorded: dict) -> str:
    """The first record whose description differs, or that one side lacks."""
    old = {record["name"]: record for record in recorded["records"]}
    for record in now["records"]:
        if old.get(record["name"]) != record:
            return record["name"]
    new = {record["name"] for record in now["records"]}
    gone = [name for name in old if name not in new]
    return gone[0] if gone else "the records' order"


def write(schema: dict) -> None:
    LOCK.parent.mkdir(parents=True, exist_ok=True)
    golden_update.write_text(
        LOCK, json.dumps(schema, indent=1) + "\n", str(LOCK.relative_to(REPO))
    )


def version_constant(node: str) -> str:
    """The constant that holds plugin node @p node's version: instrumentState's is kInstrumentStateVersion."""
    return f"k{node[:1].upper()}{node[1:]}Version in {NODES}"


def node_unbumped(now: dict, recorded: dict) -> str | None:
    """Why a plugin node's records changed with its version left as recorded; None when none did.

    A node's records are those it reaches now and those it reached when recorded. A node the lock does not record yet
    has nothing to be tied to.
    """
    old = {record["name"]: record for record in recorded["records"]}
    new = {record["name"]: record for record in now["records"]}
    recorded_nodes = {node["name"]: node for node in recorded.get("nodes", [])}
    for node in now.get("nodes", []):
        before = recorded_nodes.get(node["name"])
        if before is None or node["version"] != before["version"]:
            continue
        reach = node["records"] + [
            name for name in before["records"] if name not in node["records"]
        ]
        for name in reach:
            if new.get(name) != old.get(name):
                return (
                    f"schema-lock: {name} changed in node {node['name']} but its version is still "
                    f"{node['version']}: bump {version_constant(node['name'])}"
                )
    return None


def judge(now: dict, recorded: dict, update: bool) -> tuple[int, str, bool]:
    """Judge schema dump @p now against the lock @p recorded.

    Returns the exit code, the message (stdout when the code is 0, else stderr) and whether to write @p now as the lock.
    """
    unbumped = node_unbumped(now, recorded)
    if unbumped:
        return 1, unbumped, False
    same_schema = now["records"] == recorded["records"]
    same_revision = now["revision"] == recorded["revision"]
    same_nodes = now.get("nodes") == recorded.get("nodes")
    if same_schema and same_revision:
        if same_nodes:
            return 0, f"schema-lock: OK at revision {now['revision']}", False
        if update:
            return (
                0,
                f"schema-lock: recorded the plugin nodes at revision {now['revision']}",
                True,
            )
        return (
            1,
            (
                f"schema-lock: the plugin nodes (their versions or reach) differ from the lock, the records do not: "
                f"re-record with {RERECORD}"
            ),
            False,
        )
    if same_schema:
        return (
            1,
            f"schema-lock: the revision moved but the schema did not: put {REVISION} back to {recorded['revision']}",
            False,
        )
    if same_revision:
        return (
            1,
            (
                f"schema-lock: the schema changed at {first_change(now, recorded)} but the revision is still "
                f"{now['revision']}: bump {REVISION}, then re-record with {RERECORD}"
            ),
            False,
        )
    if update:
        return 0, f"schema-lock: re-recorded at revision {now['revision']}", True
    return (
        1,
        (
            f"schema-lock: revision {now['revision']} (changed at {first_change(now, recorded)}) is not recorded: "
            f"re-record with {RERECORD}"
        ),
        False,
    )


def main() -> int:
    if not (TREE / "build.ninja").exists():
        print(
            "schema-lock: configure the host tree first (./dbt test unit)",
            file=sys.stderr,
        )
        return 2
    now = dump()
    names = [record["name"] for record in now["records"]]
    twice = sorted({name for name in names if names.count(name) > 1})
    if twice:
        print(
            f"schema-lock: two records share a name ({', '.join(twice)}): give each its own",
            file=sys.stderr,
        )
        return 1
    update = golden_update.updating()
    if not LOCK.exists():
        if update:
            write(now)
            print(f"schema-lock: recorded revision {now['revision']}")
            return 0
        print(
            f"schema-lock: no lock recorded; record one with {RERECORD}",
            file=sys.stderr,
        )
        return 1
    code, message, record = judge(now, json.loads(LOCK.read_text()), update)
    if record:
        write(now)
    print(message, file=sys.stdout if code == 0 else sys.stderr)
    return code


if __name__ == "__main__":
    sys.exit(main())
