"""Tests for runtime_check_compare.py.

Gate runtime-check-compare:
    the runtime self-check comparison passes two runs whose rtcheck_ values agree, and fails naming each group that
    differs or that only one run has, and fails a run whose own sweep counted any failure; an out-of-range group,
    which the C standard leaves unspecified, may differ
"""

import io
import json
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

import runtime_check_compare


def run_doc(info: dict[str, str]) -> dict:
    return {"meta": {"info": {"dbgauthstatus": "0x000000ff", **info}}, "records": []}


class CompareTest(unittest.TestCase):
    def compare(self, a: dict[str, str], b: dict[str, str]) -> tuple[int, str]:
        with tempfile.TemporaryDirectory() as tmp:
            pa, pb = Path(tmp) / "a.json", Path(tmp) / "b.json"
            pa.write_text(json.dumps(run_doc(a)))
            pb.write_text(json.dumps(run_doc(b)))
            out = io.StringIO()
            with redirect_stdout(out):
                code = runtime_check_compare.main([str(pa), str(pb)])
        return code, out.getvalue()

    def test_equal_runs_pass(self) -> None:
        info = {"rtcheck_llround": "0x12345678", "rtcheck_strtol": "0x9abcdef0"}
        code, out = self.compare(info, info)
        self.assertEqual(code, 0)
        self.assertIn("2 groups agree", out)

    def test_a_differing_group_fails_naming_it(self) -> None:
        code, out = self.compare(
            {"rtcheck_llround": "0x12345678", "rtcheck_strtol": "0x9abcdef0"},
            {"rtcheck_llround": "0x12345678", "rtcheck_strtol": "0x00000001"},
        )
        self.assertEqual(code, 1)
        self.assertIn("rtcheck_strtol: 0x9abcdef0 != 0x00000001", out)
        self.assertNotIn("rtcheck_llround:", out)

    def test_a_group_only_one_run_has_fails(self) -> None:
        code, out = self.compare(
            {"rtcheck_llround": "0x1"},
            {"rtcheck_llround": "0x1", "rtcheck_atoi": "0x2"},
        )
        self.assertEqual(code, 1)
        self.assertIn("rtcheck_atoi: missing != 0x2", out)

    def test_a_sweep_with_failures_fails_even_when_both_runs_agree(self) -> None:
        info = {
            "rtcheck_sweep_f32_text": "0x1",
            "rtcheck_mem_memcpy_failures": "0x00000003",
        }
        code, out = self.compare(info, info)
        self.assertEqual(code, 1)
        self.assertIn("rtcheck_mem_memcpy_failures = 3", out)

    def test_zero_failures_pass(self) -> None:
        info = {
            "rtcheck_sweep_f32_text": "0x1",
            "rtcheck_sweep_f32_failures": "0x00000000",
        }
        code, _ = self.compare(info, info)
        self.assertEqual(code, 0)

    def test_an_unspecified_group_may_differ(self) -> None:
        code, out = self.compare(
            {"rtcheck_llround": "0x1", "rtcheck_llround_out_of_range": "0x2"},
            {"rtcheck_llround": "0x1", "rtcheck_llround_out_of_range": "0x3"},
        )
        self.assertEqual(code, 0)
        self.assertIn(
            "rtcheck_llround_out_of_range: 0x2 != 0x3 (unspecified: passes)", out
        )

    def test_an_unspecified_group_only_one_run_has_fails(self) -> None:
        code, _ = self.compare(
            {"rtcheck_llround": "0x1"},
            {"rtcheck_llround": "0x1", "rtcheck_lround_out_of_range": "0x2"},
        )
        self.assertEqual(code, 1)

    def test_runs_without_the_check_fail(self) -> None:
        code, out = self.compare({}, {})
        self.assertEqual(code, 1)
        self.assertIn("no rtcheck_", out)


if __name__ == "__main__":
    unittest.main()
