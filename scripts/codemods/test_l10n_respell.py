# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""l10n_respell: each legacy spelling becomes its ui/l10n one, and respelled code is left alone.

Gate l10n-respell-selftest:
    the respell rewrites the legacy string names, lookups and includes as ui/l10n's, leaves code already respelled
    as it is, and refuses a name it cannot map rather than guess
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import l10n_respell

LEGACY = {
    "Empty": "EMPTY_STRING",
    "ErrorSdCard": "STRING_FOR_ERROR_SD_CARD",
    "Mpe": "STRING_FOR_MPE",
    "Lfo1": "STRING_FOR_LFO1",
    "Lfo2": "STRING_FOR_LFO2",
    "LfoType": "STRING_FOR_LFO_TYPE",
    "IterationStep1": "STRING_FOR_ITERATION_STEP_1",
    "IterationStep2": "STRING_FOR_ITERATION_STEP_2",
}
UI = "namespace deluge::ui::scenes {\n"


def respell(source: str) -> str:
    return l10n_respell.respell(source, l10n_respell.names_by_legacy(LEGACY))


class EnumeratorTest(unittest.TestCase):
    def test_the_fully_qualified_spelling_names_the_ui_id(self) -> None:
        self.assertEqual(
            respell("f(deluge::l10n::String::STRING_FOR_MPE);"),
            "f(deluge::ui::l10n::TextId::Mpe);",
        )

    def test_a_root_qualified_spelling_names_the_ui_id(self) -> None:
        self.assertEqual(
            respell("f(::deluge::l10n::String::EMPTY_STRING);"),
            "f(deluge::ui::l10n::TextId::Empty);",
        )

    def test_l10n_qualified_in_the_ui_namespace_stays_relative(self) -> None:
        self.assertEqual(
            respell(UI + "f(l10n::String::STRING_FOR_MPE);"),
            UI + "f(l10n::TextId::Mpe);",
        )

    def test_l10n_qualified_outside_the_ui_namespace_is_fully_qualified(self) -> None:
        self.assertEqual(
            respell("namespace deluge::gui {\nf(l10n::String::STRING_FOR_MPE);"),
            "namespace deluge::gui {\nf(deluge::ui::l10n::TextId::Mpe);",
        )

    def test_a_file_that_aliases_the_ui_namespace_as_l10n_stays_relative(self) -> None:
        source = "namespace l10n = deluge::ui::l10n;\nf(l10n::String::STRING_FOR_MPE);"
        self.assertEqual(
            respell(source),
            "namespace l10n = deluge::ui::l10n;\nf(l10n::TextId::Mpe);",
        )

    def test_an_alias_of_the_legacy_namespace_names_the_ui_one(self) -> None:
        self.assertEqual(
            respell("namespace l10n = deluge::l10n;\nf(l10n::String::STRING_FOR_MPE);"),
            "namespace l10n = deluge::ui::l10n;\nf(l10n::TextId::Mpe);",
        )

    def test_the_bare_enumerator_names_the_id_by_its_type(self) -> None:
        self.assertEqual(
            respell("{STRING_FOR_ERROR_SD_CARD, 1},"), "{TextId::ErrorSdCard, 1},"
        )

    def test_a_comment_naming_a_legacy_id_names_the_new_one(self) -> None:
        self.assertEqual(
            respell("/// named `STRING_FOR_MPE`"), "/// named `TextId::Mpe`"
        )

    def test_a_token_pasted_name_pastes_onto_its_key_prefix(self) -> None:
        self.assertEqual(
            respell("sid(deluge::l10n::String::STRING_FOR_LFO##n)"),
            "sid(deluge::ui::l10n::TextId::Lfo##n)",
        )
        self.assertEqual(
            respell("sid(deluge::l10n::String::STRING_FOR_ITERATION_STEP_##i)"),
            "sid(deluge::ui::l10n::TextId::IterationStep##i)",
        )

    def test_a_token_pasted_name_with_no_ids_is_refused(self) -> None:
        with self.assertRaises(l10n_respell.RespellError):
            respell("sid(STRING_FOR_NOPE##n)")

    def test_a_comment_naming_an_id_that_never_was_is_left_alone(self) -> None:
        source = "f(); // there is no `STRING_FOR_SYNTH` to name"
        self.assertEqual(respell(source), source)

    def test_a_name_in_quotes_is_left_alone(self) -> None:
        source = 'f("STRING_FOR_MPE"); // its key "STRING_FOR_MPE"\n'
        self.assertEqual(respell(source), source)

    def test_a_comment_quoting_upstream_keeps_its_names(self) -> None:
        source = "// origin/main's STRING_FOR_MPE\n// upstream raises STRING_FOR_ERROR_SD_CARD\n"
        self.assertEqual(respell(source), source)

    def test_a_line_marked_keep_is_left_alone(self) -> None:
        source = "f(STRING_FOR_MPE); // l10n-respell: keep\ng(STRING_FOR_MPE);\n"
        self.assertEqual(
            respell(source),
            "f(STRING_FOR_MPE); // l10n-respell: keep\ng(TextId::Mpe);\n",
        )

    def test_a_file_marked_skip_is_left_alone(self) -> None:
        source = '// l10n-respell: skip-file (tests the legacy layer)\n#include "gui/l10n/short_label.h"\nf(STRING_FOR_MPE);\n'
        self.assertEqual(respell(source), source)

    def test_a_longer_name_sharing_a_prefix_is_not_cut(self) -> None:
        with self.assertRaises(l10n_respell.RespellError):
            respell("f(STRING_FOR_MPE_ZONE);")


class TypeTest(unittest.TestCase):
    def test_the_qualified_type_becomes_text_id(self) -> None:
        self.assertEqual(
            respell("void f(deluge::l10n::String id);"),
            "void f(deluge::ui::l10n::TextId id);",
        )

    def test_the_count_becomes_k_text_count(self) -> None:
        self.assertEqual(
            respell("std::array<int, deluge::l10n::kNumStrings> a;"),
            "std::array<int, deluge::ui::l10n::kTextCount> a;",
        )

    def test_a_using_declaration_respells_its_bare_uses(self) -> None:
        source = (
            "using deluge::l10n::String;\nString id = String::STRING_FOR_MPE;\n"
            "util::String keep;"
        )
        self.assertEqual(
            respell(source),
            "using deluge::ui::l10n::TextId;\nTextId id = TextId::Mpe;\n"
            "util::String keep;",
        )

    def test_a_bare_string_id_in_the_ui_namespace_is_qualified_relative(self) -> None:
        self.assertEqual(
            respell(UI + "sid(String::STRING_FOR_MPE);"), UI + "sid(l10n::TextId::Mpe);"
        )

    def test_a_respelled_using_leaves_bare_string_alone(self) -> None:
        source = "using deluge::ui::l10n::TextId;\nString name; // a String here\n"
        self.assertEqual(respell(source), source)

    def test_a_legacy_using_respells_code_but_not_prose_or_text(self) -> None:
        source = (
            'using deluge::l10n::String;\nString id; // a String here\nf("String");\n'
        )
        self.assertEqual(
            respell(source),
            'using deluge::ui::l10n::TextId;\nTextId id; // a String here\nf("String");\n',
        )

    def test_without_a_using_declaration_a_bare_string_is_left_alone(self) -> None:
        self.assertEqual(respell("String name;"), "String name;")

    def test_a_using_enum_names_the_new_type(self) -> None:
        self.assertEqual(
            respell("using deluge::l10n::String;\nusing enum String;"),
            "using deluge::ui::l10n::TextId;\nusing enum TextId;",
        )


class CallTest(unittest.TestCase):
    def test_each_lookup_becomes_its_ui_function(self) -> None:
        source = (
            "deluge::l10n::get(a); deluge::l10n::getView(b); "
            "deluge::l10n::shortLabel(c); deluge::l10n::shortForm(d);"
        )
        self.assertEqual(
            respell(source),
            "deluge::ui::l10n::c_str(a); deluge::ui::l10n::text(b); "
            "deluge::ui::l10n::label(c); deluge::ui::l10n::short_text(d);",
        )

    def test_a_relative_lookup_in_the_ui_namespace_stays_relative(self) -> None:
        self.assertEqual(respell(UI + "l10n::get(a);"), UI + "l10n::c_str(a);")

    def test_a_member_named_get_is_left_alone(self) -> None:
        self.assertEqual(
            respell("cache.get(a); l10n.get(b);"), "cache.get(a); l10n.get(b);"
        )


class IncludeTest(unittest.TestCase):
    def test_the_strings_header_becomes_the_id_module(self) -> None:
        self.assertEqual(
            respell('#include "gui/l10n/strings.h"\nimport std;\n'),
            "import std;\nimport deluge.ui.l10n.id;\n",
        )

    def test_an_include_with_a_trailing_comment_is_respelled(self) -> None:
        self.assertEqual(
            respell('#include "gui/l10n/strings.h" // the ids\nimport std;\n'),
            "import std;\nimport deluge.ui.l10n.id;\n",
        )

    def test_the_import_joins_the_run_after_the_includes_std_first_then_by_name(
        self,
    ) -> None:
        source = (
            '#include "a.h"\n#include "gui/l10n/l10n.h"\n\nimport early;\n\n#include "b.h"\n\n'
            "import std;\nimport alpha;\nimport zeta;\n\nint x;\n"
        )
        self.assertEqual(
            respell(source),
            '#include "a.h"\n\nimport early;\n\n#include "b.h"\n\n'
            "import std;\nimport alpha;\nimport deluge.ui.l10n;\nimport zeta;\n\nint x;\n",
        )

    def test_without_an_import_run_the_import_starts_one_after_the_includes(
        self,
    ) -> None:
        source = (
            '#include "a.h"\n#include "gui/l10n/strings.h"\n#include "b.h"\n\nint x;\n'
        )
        self.assertEqual(
            respell(source),
            '#include "a.h"\n#include "b.h"\n\nimport deluge.ui.l10n.id;\n\nint x;\n',
        )

    def test_the_lookup_headers_become_the_library_module_once(self) -> None:
        source = '#include "gui/l10n/l10n.h"\n#include "gui/l10n/short_label.h"\n#include "gui/l10n/strings.h"\n'
        self.assertEqual(respell(source), "import deluge.ui.l10n;\n")

    def test_an_import_already_there_is_not_repeated(self) -> None:
        source = '#include "gui/l10n/l10n.h"\nimport deluge.ui.l10n;\n'
        self.assertEqual(respell(source), "import deluge.ui.l10n;\n")

    def test_a_module_unit_imports_after_its_declaration(self) -> None:
        source = 'module;\n#include "gui/l10n/strings.h"\nexport module m;\nimport std;\nimport zeta;\n'
        self.assertEqual(
            respell(source),
            "module;\nexport module m;\nimport std;\nimport deluge.ui.l10n.id;\nimport zeta;\n",
        )


class LanguageTest(unittest.TestCase):
    def test_an_assignment_of_english_is_deleted(self) -> None:
        source = "Rig() {\n\tdeluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;\n\tx();\n}\n"
        self.assertEqual(respell(source), "Rig() {\n\tx();\n}\n")

    def test_a_hook_that_only_assigned_english_goes(self) -> None:
        source = "\tbefore_all([] { deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english; });\n\tit();\n"
        self.assertEqual(respell(source), "\tit();\n")

    def test_an_inline_assignment_of_english_is_deleted(self) -> None:
        self.assertEqual(
            respell(
                "\tRig() { deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english; }\n"
            ),
            "\tRig() {}\n",
        )

    def test_the_language_header_goes_when_nothing_names_it(self) -> None:
        source = '#include "gui/l10n/language.h"\nl10n::chosenLanguage = &l10n::built_in::english;\n'
        self.assertEqual(respell(source), "")

    def test_the_language_header_goes_when_only_a_comment_names_the_language(
        self,
    ) -> None:
        source = '#include "gui/l10n/language.h"\n// the Language was chosenLanguage\nint x;\n'
        self.assertEqual(
            respell(source), "// the Language was chosenLanguage\nint x;\n"
        )

    def test_the_language_header_stays_while_something_names_it(self) -> None:
        source = (
            '#include "gui/l10n/language.h"\nauto* p = deluge::l10n::chosenLanguage;\n'
        )
        self.assertEqual(respell(source), source)


class RunTest(unittest.TestCase):
    def test_respelled_code_is_left_alone(self) -> None:
        once = respell(
            UI + '#include "gui/l10n/l10n.h"\nl10n::get(l10n::String::STRING_FOR_MPE);'
        )
        self.assertEqual(respell(once), once)

    def test_main_rewrites_only_changed_files_and_names_them(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            legacy = Path(root, "legacy.json")
            legacy.write_text('{"Mpe": "STRING_FOR_MPE"}', encoding="utf-8")
            changed = Path(root, "src", "a.cpp")
            same = Path(root, "src", "b.h")
            changed.parent.mkdir()
            changed.write_text("f(STRING_FOR_MPE);", encoding="utf-8")
            same.write_text("g();", encoding="utf-8")
            written = l10n_respell.run([Path(root, "src")], legacy)
            self.assertEqual(written, [changed])
            self.assertEqual(changed.read_text(encoding="utf-8"), "f(TextId::Mpe);")
            self.assertEqual(same.read_text(encoding="utf-8"), "g();")


if __name__ == "__main__":
    unittest.main()
