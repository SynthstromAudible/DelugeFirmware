"""check_scale_ids reads both tables and refuses a difference.

Gate scale-ids:
    the upgrader's built-in scale ids (tools/deluge-upgrade/src/scale_ids.rs) are the firmware's
    (src/music/core/scales.cppm kBuiltInScaleDefs), the same ids in the same order: a song's disabled scales are named by them
"""

import unittest

import check_scale_ids


class ReadsBothTables(unittest.TestCase):
    def test_reads_the_firmware_table_in_order(self):
        text = 'x kBuiltInScaleDefs{{\n {.id = "major", .name = "MAJOR"},\n {.id = "minor"}}};\n{.id = "later"}'
        self.assertEqual(check_scale_ids.firmware_ids(text), ["major", "minor"])

    def test_reads_the_upgrader_table_in_order(self):
        text = 'pub const BUILT_IN_SCALE_IDS: [&str; 2] = [\n    "major",\n    "minor",\n];\nconst X: &str = "no";'
        self.assertEqual(check_scale_ids.upgrader_ids(text), ["major", "minor"])

    def test_the_repository_tables_agree(self):
        self.assertEqual(check_scale_ids.main(), 0)


if __name__ == "__main__":
    unittest.main()
