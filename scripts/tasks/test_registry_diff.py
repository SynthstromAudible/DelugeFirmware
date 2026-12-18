"""Unit tests for registry_diff.py: which entries a tests/registry.toml change touches, and when it widens."""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

import registry_diff as rd

BASE = """
[template.t]
kind = "unit"

[[harness]]
name = "a"
template = "t"
runtime_s = 1

[[harness]]
name = "b"
runtime_s = 2

[area.ui]
paths = ["src/ui/**"]
"""


class DiffTest(unittest.TestCase):
    def test_an_edited_entry_is_changed_and_nothing_widens(self):
        d = rd.diff(BASE, BASE.replace("runtime_s = 2", "runtime_s = 3"))
        self.assertEqual((d.changed, d.widen), ({"b"}, None))

    def test_an_unchanged_registry_changes_nothing(self):
        self.assertEqual(
            rd.diff(BASE, BASE + "\n# a comment\n"), rd.RegistryDiff(set(), None)
        )

    def test_an_added_entry_is_changed_and_a_removed_one_is_not(self):
        added = BASE + '\n[[harness]]\nname = "c"\nruntime_s = 1\n'
        self.assertEqual(rd.diff(BASE, added).changed, {"c"})
        self.assertEqual(rd.diff(added, BASE).changed, set())

    def test_a_template_edit_changes_the_entries_that_use_it(self):
        d = rd.diff(BASE, BASE.replace('kind = "unit"', 'kind = "gate"'))
        self.assertEqual(d.changed, {"a"})

    def test_a_selection_table_edit_widens(self):
        d = rd.diff(BASE, BASE.replace('"src/ui/**"', '"src/ui/**", "src/x/**"'))
        self.assertIn("changes the selection tables", d.widen)

    def test_an_unreadable_or_missing_old_registry_widens(self):
        self.assertIn("does not load", rd.diff("not = [toml", BASE).widen)
        self.assertIn("does not load", rd.diff("[stray]\nx = 1\n", BASE).widen)
        self.assertIn("does not load", rd.diff(None, BASE).widen)


if __name__ == "__main__":
    unittest.main()
