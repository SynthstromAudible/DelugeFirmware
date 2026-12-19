"""Tests for check_build_paths.py: only CMake compiles our C++.

Gate build-paths-selftest:
    the tree holds no build script that compiles C++ with cc::Build (but for the allowlisted frozen oracle) and no
    script that runs a C++ compiler on a source under src/ or tests/, and the checker refuses both
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import check_build_paths as cbp


class BuildPaths(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def plant(self, rel: str, text: str) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def test_the_tree_compiles_no_cpp_outside_cmake(self):
        self.assertEqual(cbp.findings(), [])

    def test_build_rs_compiling_cpp_is_refused(self):
        self.plant(
            "src/x/build.rs",
            'fn main() { cc::Build::new().cpp(true).file("a.cpp").compile("a"); }\n',
        )
        self.assertEqual(
            [f.path for f in cbp.findings(self.root)], [Path("src/x/build.rs")]
        )

    def test_build_rs_linking_only_passes(self):
        self.plant(
            "src/x/build.rs", 'fn main() { println!("cargo:rustc-link-arg=x"); }\n'
        )
        self.assertEqual(cbp.findings(self.root), [])

    def test_allowlisted_oracle_passes(self):
        self.plant(
            cbp.ALLOWED[0], 'fn main() { cc::Build::new().cpp(true).compile("o"); }\n'
        )
        self.assertEqual(cbp.findings(self.root), [])

    def test_script_compiling_our_source_is_refused(self):
        self.plant("tests/x/run.sh", "clang++ -std=c++23 src/a.cpp -o a\n")
        # A compiler held in a variable of another name is out of the pattern (the module doc's known limit).
        self.plant("tools/y.py", "subprocess.run([cxx, '-O2', 'tests/b.cpp'])\n")
        self.plant("scripts/z.sh", '"${CXX}" -c "${root}/src/deluge/c.cpp"\n')
        self.assertEqual(
            sorted(f.path for f in cbp.findings(self.root)),
            [Path("scripts/z.sh"), Path("tests/x/run.sh")],
        )

    def test_script_naming_a_compiler_without_our_source_passes(self):
        self.plant("scripts/w.sh", "echo clang++ is the host compiler\n")
        self.assertEqual(cbp.findings(self.root), [])

    def test_a_python_test_modules_compile_lines_are_data(self):
        self.plant(
            "scripts/test_db.py",
            '"command": "clang++ -c -o o /r/src/music/scales.cpp",\n',
        )
        self.assertEqual(cbp.findings(self.root), [])

    def test_build_and_vendored_directories_are_not_read(self):
        self.plant("build/x/run.sh", "clang++ src/a.cpp\n")
        self.plant("third_party/y/build.rs", "cc::Build::new().cpp(true);\n")
        self.assertEqual(cbp.findings(self.root), [])


if __name__ == "__main__":
    unittest.main()
