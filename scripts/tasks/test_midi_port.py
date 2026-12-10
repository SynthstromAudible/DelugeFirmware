# Copyright © 2026 Synthstrom Audible Limited
#
# This file is part of The Synthstrom Audible Deluge Firmware.
# Licensed under the GNU General Public License v3 or later; see LICENSE.
"""Tests for util.ensure_midi_port: dbt's MIDI tools take the Deluge's first port (MIDI) unless told otherwise."""

from __future__ import annotations

import contextlib
import io
import unittest

import util


class FakeMidi:
    """A python-rtmidi port list."""

    def __init__(self, ports: list[str]) -> None:
        self.ports = ports

    def get_ports(self) -> list[str]:
        return self.ports

    def get_port_name(self, port: int) -> str:
        return self.ports[port]


TWO_PORTS = FakeMidi(
    ["Midi Through:0", "Deluge:Deluge MIDI 20:0", "Deluge:Deluge MPE 20:1"]
)


class EnsureMidiPort(unittest.TestCase):
    def ensure(self, midi: FakeMidi, port: int | None) -> int:
        with (
            contextlib.redirect_stderr(io.StringIO()),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            return util.ensure_midi_port("output", midi, port)

    def test_defaults_to_the_first_deluge_port(self) -> None:
        self.assertEqual(self.ensure(TWO_PORTS, None), 1)

    def test_keeps_an_explicit_port(self) -> None:
        self.assertEqual(self.ensure(TWO_PORTS, 2), 2)


if __name__ == "__main__":
    unittest.main()
