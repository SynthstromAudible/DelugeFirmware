#!/usr/bin/env python3
"""ui_flows.py -- play UI flows on the host app, delugemu or the device, and compare two runs.

The commands are in tools/ui_flows/cli.py.

Gate ui-flows-determinism:
    every flow in tests/ui-scripts/flows, flows-card and flows-songs is played on each card its `# card:` header
    names, twice, by this checkout's golden_vt_render; every snapshot (panels, LEDs, pads and the DIN MIDI sent) must
    be the same and no leg may fail, so a comparison of a change with its base shows behaviour and never the host
    app's own nondeterminism

Gate ui-device:
    tests/ui-scripts/device's compared flows run on the real Deluge on the probe rig and in delugemu on the same
    rig-harness image and the rig's settings, each flow on the card the rig holds; every snapshot must agree as two
    backends do (ui_flows/compare.py): the device's window within delugemu's or delugemu's within the device's, pad
    flashes and PIC settings included

Gate ui-device-record:
    tests/ui-scripts/device's record-only flows run on the rig and keep its snapshots and debug output (the
    playhead-move timings an ALPHA image prints) for reading by hand
"""

import sys

# Run as a script, this file's directory is first on sys.path, and the package tools/ui_flows/ wins over this module
# of the same name: Python's import looks for a package before a module in each directory.
from ui_flows.cli import main

if __name__ == "__main__":
    sys.exit(main())
