#! /usr/bin/env python3
"""Unit tests for check_history_wipes.py: only a song load, a cleared song and the logger itself throw away the whole
undo history.

Run directly with:
    python3 scripts/tasks/test_check_history_wipes.py
"""

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import check_history_wipes as chw

#: The call sites the census allows, planted as a tree of their own.
ALLOWED_TREE = {
    "deluge/storage/load/song_loader.cpp": "actionLogger.deleteAllLogs();\nactionLogger.deleteAllLogs();\n",
    "deluge/storage/load/song_actions.cpp": "actionLogger.deleteAllLogs();\n",
    "deluge/model/action/action_logger.cpp": "void ActionLogger::deleteAllLogs() {}\n\tdeleteAllLogs();\n\tdeleteAllLogs();\n",
    "deluge/model/action/action_logger.h": "\tvoid deleteAllLogs();\n",
    "deluge/model/action/logger_steps.cpp": "\tactionLogger.deleteAllLogs();\n",
}


class Census(unittest.TestCase):
    def findings(self, extra: dict[str, str]) -> list[str]:
        """The census of a src tree holding the allowed sites and @p extra (paths relative to src)."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for rel, text in {**ALLOWED_TREE, **extra}.items():
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text)
            return chw.census(root)

    def test_the_allowed_sites_pass(self):
        self.assertEqual(self.findings({}), [])

    def test_a_scene_wiping_through_a_port_is_found(self):
        found = self.findings(
            {"ui/scenes/slicing/slicer_scene.cpp": "\t\td->delete_all_logs();\n"}
        )
        self.assertEqual(len(found), 1)
        self.assertIn("slicer_scene.cpp:1", found[0])

    def test_a_port_declaring_the_wipe_is_found(self):
        found = self.findings(
            {
                "ui/scenes/bind/ports/device_actions.h": "\tvirtual void delete_all_logs() = 0;\n"
            }
        )
        self.assertEqual(len(found), 1)

    def test_a_model_wipe_outside_a_load_is_found(self):
        found = self.findings(
            {"deluge/model/song/song.cpp": "\t\tactionLogger.deleteAllLogs();\n"}
        )
        self.assertEqual(len(found), 1)

    def test_a_wipe_through_the_history_api_is_found(self):
        found = self.findings(
            {
                "deluge/gui/views/session_view.cpp": "\tdeluge::model::history().clear();\n"
            }
        )
        self.assertEqual(len(found), 1)
        self.assertIn("session_view.cpp:1", found[0])

    def test_a_load_clearing_through_the_history_api_counts(self):
        tree = {
            "deluge/storage/load/song_actions.cpp": "\thistory().clear();\n",
        }
        self.assertEqual(self.findings(tree), [])

    def test_a_comment_naming_the_wipe_is_not_a_call(self):
        self.assertEqual(
            self.findings(
                {"deluge/model/song/song.cpp": "// no deleteAllLogs() here\n"}
            ),
            [],
        )

    def test_a_load_wiping_once_more_is_found(self):
        tree = {
            "deluge/storage/load/song_actions.cpp": "actionLogger.deleteAllLogs();\nactionLogger.deleteAllLogs();\n"
        }
        self.assertEqual(len(self.findings(tree)), 1)

    def test_a_further_wipe_in_the_logger_is_found(self):
        tree = {
            "deluge/model/action/action_logger.cpp": "void ActionLogger::deleteAllLogs() {}\n"
            + "\tdeleteAllLogs();\n" * 3
        }
        self.assertEqual(len(self.findings(tree)), 1)

    def test_a_load_that_stops_wiping_is_found(self):
        self.assertEqual(
            len(self.findings({"deluge/storage/load/song_actions.cpp": "\n"})), 1
        )


if __name__ == "__main__":
    unittest.main()
