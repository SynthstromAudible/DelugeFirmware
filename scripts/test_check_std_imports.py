"""Tests for check_std_imports: textual standard headers become one import per file."""

from __future__ import annotations

import unittest

import check_std_imports as csi


class Rewrite(unittest.TestCase):
    def test_cpp_headers_become_one_import_std(self):
        src = '#include "a.h"\n#include <vector>\n#include <optional>\nint x;\n'
        self.assertEqual(csi.rewrite(src), '#include "a.h"\nimport std;\nint x;\n')

    def test_a_c_header_whose_macros_are_unused_makes_it_std_compat(self):
        src = "#include <cstdint>\n#include <vector>\nuint32_t x;\n"
        self.assertEqual(csi.rewrite(src), "import std.compat;\nuint32_t x;\n")

    def test_a_c_header_whose_macros_are_used_stays(self):
        src = "#include <cstdint>\n#include <vector>\nauto x = UINT32_MAX;\n"
        self.assertEqual(
            csi.rewrite(src), "#include <cstdint>\nimport std;\nauto x = UINT32_MAX;\n"
        )

    def test_a_macro_named_only_in_a_comment_does_not_keep_the_header(self):
        src = "#include <cstdint>\n// saved as INT32_MIN\n/* or UINT8_MAX */\nint32_t x;\n"
        self.assertEqual(
            csi.rewrite(src),
            "import std.compat;\n// saved as INT32_MIN\n/* or UINT8_MAX */\nint32_t x;\n",
        )

    def test_macro_only_headers_and_dot_h_headers_stay(self):
        src = "#include <cassert>\n#include <stdint.h>\nint x;\n"
        self.assertEqual(csi.rewrite(src), src)

    def test_a_module_units_fragment_loses_them_and_the_import_follows_the_module_line(
        self,
    ):
        src = "module;\n#include <array>\n#include <cstddef>\nexport module m:p;\nexport int x;\n"
        self.assertEqual(
            csi.rewrite(src),
            "module;\nexport module m:p;\nimport std.compat;\nexport int x;\n",
        )

    def test_it_is_idempotent(self):
        src = "#include <cstddef>\n#include <vector>\nint x;\n"
        once = csi.rewrite(src)
        self.assertEqual(csi.rewrite(once), once)

    def test_an_existing_import_std_is_upgraded_not_duplicated(self):
        src = "import std;\n#include <cstring>\nvoid f() { memcpy(0, 0, 0); }\n"
        self.assertEqual(
            csi.rewrite(src), "import std.compat;\nvoid f() { memcpy(0, 0, 0); }\n"
        )

    def test_a_standard_header_named_in_quotes_counts(self):
        src = '#include "algorithm"\n#include "a.h"\nint x;\n'
        self.assertEqual(csi.rewrite(src), 'import std;\n#include "a.h"\nint x;\n')


if __name__ == "__main__":
    unittest.main()
