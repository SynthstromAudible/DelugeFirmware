"""Tests for check_flag_paths.py: no compile definition names a checkout or build directory.

Gate flag-paths-selftest:
    no CMake file gives a compile definition a checkout or build directory, and the checker refuses one planted
    through each definition call, a DEFINITIONS keyword and a directory generator expression
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import check_flag_paths as cfp


class FlagPaths(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def plant(self, rel: str, text: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def values(self) -> list[str]:
        return [f.value for f in cfp.findings(self.root)]

    def test_the_tree_has_no_path_definitions(self):
        self.assertEqual(cfp.findings(), [])

    def test_target_compile_definitions_with_a_directory_is_refused(self):
        self.plant(
            "tests/x/CMakeLists.txt",
            "target_compile_definitions(x PRIVATE\n"
            '  FIXTURES="${CMAKE_CURRENT_LIST_DIR}/fixtures"\n'
            "  PLAIN=1)\n",
        )
        found = cfp.findings(self.root)
        self.assertEqual(
            [f.value for f in found], ['FIXTURES="${CMAKE_CURRENT_LIST_DIR}/fixtures"']
        )
        self.assertEqual(found[0].line, 2)

    def test_definitions_keyword_of_any_call_is_refused(self):
        self.plant(
            "tests/y/CMakeLists.txt",
            'deluge_specs_driver(y TREES host DEFINITIONS ROOT="${DELUGE_REPO_ROOT}" LIBRARIES lib)\n',
        )
        self.assertEqual(self.values(), ['ROOT="${DELUGE_REPO_ROOT}"'])

    def test_directory_generator_expression_is_refused(self):
        self.plant(
            "cmake/z.cmake",
            'set_property(TARGET z PROPERTY COMPILE_DEFINITIONS OBJ="$<TARGET_PROPERTY:app,BINARY_DIR>/o")\n',
        )
        self.assertEqual(self.values(), ['OBJ="$<TARGET_PROPERTY:app,BINARY_DIR>/o"'])

    def test_paths_outside_definitions_pass(self):
        self.plant(
            "tests/w/CMakeLists.txt",
            "target_include_directories(w PRIVATE ${CMAKE_CURRENT_LIST_DIR})\n"
            "deluge_specs_driver(w INCLUDES ${DELUGE_REPO_ROOT}/src DEFINITIONS PLAIN=1)\n"
            '# target_compile_definitions(w PRIVATE X="${CMAKE_BINARY_DIR}")\n',
        )
        self.assertEqual(self.values(), [])

    def test_build_and_hidden_directories_are_not_read(self):
        text = 'target_compile_definitions(v PRIVATE X="${CMAKE_BINARY_DIR}")\n'
        self.plant("build/CMakeLists.txt", text)
        self.plant(".superpowers/wt/a/CMakeLists.txt", text)
        self.assertEqual(self.values(), [])


if __name__ == "__main__":
    unittest.main()
