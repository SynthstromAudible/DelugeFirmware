#!/usr/bin/env python3
"""Unit tests for check_schema_lock.py's judgement: a schema change needs a revision bump, and a change to a record a
plugin node reaches needs that node's version bumped too.

Run directly with:
    python3 tests/unit/project/clean/test_check_schema_lock.py

Gate schema-lock-selftest:
    check_schema_lock.judge refuses a change to a record a plugin node reaches while the node's version stays as
    recorded (naming the node and its version constant), re-records it when the revision and the version both moved,
    judges a record outside every node as before, and records a lock's new `nodes` list only under --update
"""

import copy
import fcntl
import pathlib
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import check_schema_lock as csl


def lock() -> dict:
    """A recorded lock: a song record, and the instrument node reaching sound and lfo."""
    return {
        "revision": 14,
        "records": [
            {
                "name": "song",
                "open": True,
                "fields": [{"key": "tempo", "kind": "scalar", "form": "real"}],
            },
            {
                "name": "lfo",
                "open": True,
                "fields": [{"key": "rate", "kind": "scalar", "form": "real"}],
            },
            {
                "name": "sound",
                "open": True,
                "fields": [{"key": "lfo", "kind": "record", "record": "lfo"}],
            },
        ],
        "nodes": [
            {"name": "instrumentState", "version": 2, "records": ["lfo", "sound"]}
        ],
    }


def change_lfo(schema: dict) -> dict:
    changed = copy.deepcopy(schema)
    changed["records"][1]["fields"].append(
        {"key": "shape", "kind": "scalar", "form": "integer"}
    )
    return changed


class Judge(unittest.TestCase):
    def test_a_node_record_changed_without_its_node_version_fails_naming_the_node(self):
        now = change_lfo(lock())
        now["revision"] = 15
        code, message, record = csl.judge(now, lock(), update=True)
        self.assertEqual(code, 1)
        self.assertFalse(record)
        self.assertIn(
            "lfo changed in node instrumentState but its version is still 2", message
        )
        self.assertIn("kInstrumentStateVersion", message)

    def test_a_node_record_changed_with_both_bumped_is_re_recorded(self):
        now = change_lfo(lock())
        now["revision"] = 15
        now["nodes"][0]["version"] = 3
        code, message, record = csl.judge(now, lock(), update=True)
        self.assertEqual(code, 0, message)
        self.assertTrue(record)

    def test_a_record_outside_every_node_changed_with_the_revision_bumped_is_as_before(
        self,
    ):
        now = lock()
        now["records"][0]["fields"].append(
            {"key": "swing", "kind": "scalar", "form": "integer"}
        )
        now["revision"] = 15
        self.assertEqual(csl.judge(now, lock(), update=True)[:3:2], (0, True))
        code, message, record = csl.judge(now, lock(), update=False)
        self.assertEqual(code, 1)
        self.assertFalse(record)
        self.assertIn("is not recorded", message)

    def test_nodes_added_with_nothing_else_changed_are_recorded_under_update(self):
        recorded = lock()
        del recorded["nodes"]
        code, message, record = csl.judge(lock(), recorded, update=True)
        self.assertEqual(code, 0, message)
        self.assertTrue(record)
        code, message, record = csl.judge(lock(), recorded, update=False)
        self.assertEqual(code, 1)
        self.assertFalse(record)

    def test_an_unchanged_lock_passes(self):
        self.assertEqual(
            csl.judge(lock(), lock(), update=False),
            (0, "schema-lock: OK at revision 14", False),
        )


class DumpTest(unittest.TestCase):
    def test_the_tool_is_built_holding_the_tree_s_lock_and_its_copy_runs_without_it(
        self,
    ):
        # Built and copied out under one hold, so no build relinks what runs; run without it, so nothing waits on it.
        tree = Path(self.enterContext(tempfile.TemporaryDirectory()))
        tool = tree / "unit" / "schema_lock"
        tool.parent.mkdir(parents=True)
        tool.write_text("tool")
        lock = tree / ".build.lock"
        events = []

        def held() -> str:
            with lock.open("a") as probe:
                try:
                    fcntl.flock(probe, fcntl.LOCK_SH | fcntl.LOCK_NB)
                    return "free"
                except BlockingIOError:
                    return "held"

        def run(argv, **_):
            events.append((argv[0], held()))
            return mock.Mock(stdout='{"records": []}')

        with (
            mock.patch.object(csl, "TREE", tree),
            mock.patch.object(csl, "TOOL", tool),
            mock.patch.object(csl.subprocess, "run", side_effect=run),
        ):
            self.assertEqual(csl.dump(), {"records": []})
        (build, built), (ran, during) = events
        self.assertEqual((build, built), ("cmake", "held"))
        self.assertEqual(during, "free")
        self.assertNotEqual(Path(ran), tool)
        self.assertEqual(Path(ran).name, tool.name)


if __name__ == "__main__":
    unittest.main()
