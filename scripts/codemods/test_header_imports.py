# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""header_imports: an include of a header that became a module becomes that module's import.

Gate header-imports-selftest:
    the codemod swaps an include of a converted header for its module's import after the file's includes, merges and
    sorts the imports (a module unit's after its module declaration), leaves every other include alone, and refuses
    an include under a preprocessor conditional rather than guess
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import header_imports

MODULES = {
    "ui/widgets/oled/text": "deluge.ui.widgets.oled.text",
    "ui/widgets/core/state": "deluge.ui.widgets.core.state",
}


def resolve(header: str) -> str | None:
    return MODULES.get(header)


class RewriteTest(unittest.TestCase):
    def test_an_include_becomes_an_import_after_the_last_include(self) -> None:
        text = '#pragma once\n#include "ui/widgets/oled/text.h"\n#include "model/song/song.h"\n\nint x;\n'
        out, refused = header_imports.rewrite(text, resolve)
        self.assertEqual(
            out,
            '#pragma once\n#include "model/song/song.h"\nimport deluge.ui.widgets.oled.text;\n\nint x;\n',
        )
        self.assertEqual(refused, [])

    def test_imports_merge_sort_and_follow_existing_imports(self) -> None:
        text = (
            '#include "ui/widgets/oled/text.h"\n#include "ui/widgets/core/state.h"\n#include "ui/widgets/oled/text.h"\n'
            "import std.compat;\n\nint x;\n"
        )
        out, _ = header_imports.rewrite(text, resolve)
        self.assertEqual(
            out,
            "import std.compat;\nimport deluge.ui.widgets.core.state;\nimport deluge.ui.widgets.oled.text;\n\nint x;\n",
        )

    def test_an_existing_import_is_not_repeated(self) -> None:
        text = (
            '#include "ui/widgets/oled/text.h"\nimport deluge.ui.widgets.oled.text;\n'
        )
        out, _ = header_imports.rewrite(text, resolve)
        self.assertEqual(out, "import deluge.ui.widgets.oled.text;\n")

    def test_other_includes_are_untouched(self) -> None:
        text = '#include "ui/scenes/bind/ports/ports.h"\n#include <cstdint>\n'
        out, refused = header_imports.rewrite(text, resolve)
        self.assertEqual(out, text)
        self.assertEqual(refused, [])

    def test_a_conditional_include_is_refused_and_left(self) -> None:
        text = '#if DELUGE_HOST\n#include "ui/widgets/oled/text.h"\n#endif\n'
        out, refused = header_imports.rewrite(text, resolve)
        self.assertEqual(out, text)
        self.assertEqual(refused, ['#include "ui/widgets/oled/text.h"'])

    def test_a_module_units_converted_includes_import_after_its_declaration(
        self,
    ) -> None:
        text = (
            'module;\n#include "libdeluge/board.h"\n#include "ui/widgets/oled/text.h"\n\n'
            "module deluge.ui.widgets.oled.list;\nimport std.compat;\n\nint x;\n"
        )
        out, refused = header_imports.rewrite(text, resolve)
        self.assertEqual(
            out,
            'module;\n#include "libdeluge/board.h"\n\nmodule deluge.ui.widgets.oled.list;\nimport std.compat;\n'
            "import deluge.ui.widgets.oled.text;\n\nint x;\n",
        )
        self.assertEqual(refused, [])

    def test_a_global_fragment_left_empty_goes(self) -> None:
        text = 'module;\n#include "ui/widgets/oled/text.h"\n\nmodule deluge.ui.widgets.oled.list;\nimport std.compat;\n'
        out, _ = header_imports.rewrite(text, resolve)
        self.assertEqual(
            out,
            "module deluge.ui.widgets.oled.list;\nimport std.compat;\nimport deluge.ui.widgets.oled.text;\n",
        )

    def test_a_module_unit_with_nothing_converted_is_unchanged(self) -> None:
        text = 'module;\n#include "libdeluge/board.h"\nexport module deluge.ui.shell.leds;\nimport std.compat;\n'
        out, refused = header_imports.rewrite(text, resolve)
        self.assertEqual(out, text)
        self.assertEqual(refused, [])


class ModuleOfTest(unittest.TestCase):
    def test_a_converted_header_names_its_interfaces_module(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            (src / "ui/widgets/oled").mkdir(parents=True)
            (src / "ui/widgets/oled/text.cppm").write_text(
                "module;\nexport module deluge.ui.widgets.oled.text;\n"
            )
            self.assertEqual(
                header_imports.module_of(src, "ui/widgets/oled/text"),
                "deluge.ui.widgets.oled.text",
            )

    def test_a_header_still_present_is_not_converted(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            (src / "ui/widgets/oled").mkdir(parents=True)
            (src / "ui/widgets/oled/text.h").write_text("#pragma once\n")
            (src / "ui/widgets/oled/text.cppm").write_text(
                "export module deluge.ui.widgets.oled.text;\n"
            )
            self.assertIsNone(header_imports.module_of(src, "ui/widgets/oled/text"))

    def test_no_interface_is_not_converted(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            self.assertIsNone(
                header_imports.module_of(Path(tmp), "ui/widgets/oled/text")
            )


if __name__ == "__main__":
    unittest.main()
