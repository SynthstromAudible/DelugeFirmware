"""The scenario gate's view of a failed run's stderr."""

import unittest

import scenario_gate

LOG = "\n".join(f"[debug storage] free clusters:  {n}" for n in range(40))


class FailureExcerpt(unittest.TestCase):
    def test_starts_at_an_address_sanitizer_report(self):
        lines = scenario_gate.failure_excerpt(
            LOG + "\n==12==ERROR: AddressSanitizer: use-after-poison\nREAD of size 4"
        )
        self.assertEqual(
            lines[:2],
            ["==12==ERROR: AddressSanitizer: use-after-poison", "READ of size 4"],
        )

    def test_starts_at_an_undefined_behaviour_report(self):
        lines = scenario_gate.failure_excerpt(
            LOG + "\nclip.cpp:9:4: runtime error: index -1 out of bounds"
        )
        self.assertEqual(lines, ["clip.cpp:9:4: runtime error: index -1 out of bounds"])

    def test_shows_the_last_lines_without_a_report(self):
        lines = scenario_gate.failure_excerpt(LOG)
        self.assertEqual(len(lines), 25)
        self.assertEqual(lines[-1], "[debug storage] free clusters:  39")


if __name__ == "__main__":
    unittest.main()
