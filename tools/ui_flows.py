#!/usr/bin/env python3
"""ui_flows.py -- play UI flows on the host app, delugemu or the device, and compare two runs.

The commands are in tools/ui_flows/cli.py.
"""

import sys

from ui_flows.cli import main

if __name__ == "__main__":
    sys.exit(main())
