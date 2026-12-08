# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for enumerator_case.py: the one-word ALL-CAPS enumerators clang-tidy's CamelCase lets through.

Gate gates-selftest:
    the house enumerator scan finds every one-word ALL-CAPS enumerator (in scoped, unscoped, nested and C typedef
    enums, with attributes and initializers) and nothing in comments, strings, forward declarations or other code
"""

from __future__ import annotations

import unittest

from enumerator_case import all_caps_enumerators


class Scanning(unittest.TestCase):
    def test_one_word_all_caps_enumerators_are_found(self):
        self.assertEqual(
            all_caps_enumerators("enum class S : uint8_t { CONTINUE, TAIL };"),
            [(1, "CONTINUE"), (1, "TAIL")],
        )

    def test_a_digit_does_not_hide_one(self):
        self.assertEqual(
            all_caps_enumerators("enum class W { POLY2 };"), [(1, "POLY2")]
        )

    def test_underscored_names_are_clang_tidys_not_ours(self):
        self.assertEqual(all_caps_enumerators("enum class E { FOO_BAR };"), [])

    def test_camel_case_single_letters_and_letter_digit_pass(self):
        self.assertEqual(
            all_caps_enumerators("enum class E { Continue, A, X2, Poly2 };"), []
        )

    def test_comments_and_strings_are_not_code(self):
        text = '// enum E { BAD };\n/* enum F { BAD } */\nconst char* s = "enum G { BAD }";'
        self.assertEqual(all_caps_enumerators(text), [])

    def test_a_forward_declaration_has_no_body(self):
        self.assertEqual(
            all_caps_enumerators("enum class E : int;\nint f() { return LOUD; }"), []
        )

    def test_initializer_commas_do_not_split_an_item(self):
        self.assertEqual(
            all_caps_enumerators("enum E { First = f(1, 2), BIG = (3), Lo };"),
            [(1, "BIG")],
        )

    def test_attributes_are_skipped(self):
        self.assertEqual(
            all_caps_enumerators(
                "enum class E { OLD [[deprecated]], [[maybe_unused]] NEW };"
            ),
            [(1, "OLD"), (1, "NEW")],
        )

    def test_a_nested_enum_and_its_member_initializer(self):
        text = "struct P {\n\tenum class Kind : uint8_t { SLOT, Press } kind{Kind::SLOT};\n};"
        self.assertEqual(all_caps_enumerators(text), [(2, "SLOT")])

    def test_a_c_typedef_enum(self):
        self.assertEqual(
            all_caps_enumerators("typedef enum {\n\tRED,\n\tGreen,\n} Colour;"),
            [(2, "RED")],
        )

    def test_lines_count_from_one_across_a_body(self):
        self.assertEqual(
            all_caps_enumerators("\nenum class E {\n\tOne,\n\tTWO,\n};"), [(4, "TWO")]
        )

    def test_an_identifier_containing_enum_is_not_a_keyword(self):
        self.assertEqual(all_caps_enumerators("int my_enum { LOUD };"), [])

    def test_preprocessor_lines_in_a_body_are_not_enumerators(self):
        text = "enum class E {\n#if X\n\tAA,\n#endif\n\tBB };"
        self.assertEqual(all_caps_enumerators(text), [(3, "AA"), (5, "BB")])

    def test_an_attribute_before_the_name(self):
        self.assertEqual(
            all_caps_enumerators("enum class [[nodiscard]] E { AA };"), [(1, "AA")]
        )

    def test_a_decltype_underlying_type(self):
        self.assertEqual(
            all_caps_enumerators("enum class E : decltype(x) { AA };"), [(1, "AA")]
        )

    def test_digit_separators_are_not_char_literals(self):
        self.assertEqual(
            all_caps_enumerators("enum E { Big = 1'000, CC = 2'000 };"), [(1, "CC")]
        )

    def test_a_multi_line_raw_string_is_not_code(self):
        text = 'const char* s = R"(\nenum class E { AA };\n)";\nenum class F { BB };'
        self.assertEqual(all_caps_enumerators(text), [(4, "BB")])

    def test_template_argument_commas_do_not_split_an_item(self):
        self.assertEqual(
            all_caps_enumerators("enum E { First = T<1, BIG>::v, Lo };"), []
        )


if __name__ == "__main__":
    unittest.main()
