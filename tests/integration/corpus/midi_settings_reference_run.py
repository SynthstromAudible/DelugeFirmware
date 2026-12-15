#!/usr/bin/env python3
"""The MIDI settings converter's reference, and next's MIDI settings behaviour, from the firmware.

Gate midi-converter-reference:
    the factory follow map and each follow-file tag's params that tools/deluge-upgrade's settings pass reads
    (tests/golden/midi/converter_reference.json) must be what the firmware holds

tools/deluge-upgrade's settings pass reads the factory follow map and each follow-file tag's params from
tests/golden/midi/converter_reference.json, which the firmware's host build writes (the midi_settings_reference
driver). With no options this checks the committed reference against the firmware: a change to the factory map or the
param names fails here until the reference is re-recorded (./dbt test --update midi-converter-reference).

`./dbt test --update midi-converter-reference` re-records the reference. The expected behaviour of the old XML files
(tests/golden/midi/expected/<case>.json, from the fixtures in tests/fixtures/midi-settings/) was recorded by a
firmware that still read the XML -- next's behaviour, frozen before the XML readers went (MIDI settings stage 3) --
and is not re-recorded.
"""

import difflib
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import driver
import golden_update

REPO = Path(__file__).resolve().parents[3]
GOLDEN = REPO / "tests/golden/midi"
REFERENCE = GOLDEN / "converter_reference.json"
SCENARIO = "midi_settings_reference"
TIMEOUT = 300


def main() -> int:
    update = golden_update.updating()
    binary = str(driver.default_binary())
    with tempfile.TemporaryDirectory() as scratch:
        fresh = Path(scratch) / "reference.json"
        result = driver.run(
            binary, SCENARIO, ["reference", str(fresh)], timeout=TIMEOUT
        )
        if result.returncode != 0:
            print(f"MIDI-REFERENCE FAIL reference: {result.stderr.strip()}")
            return 1
        text = fresh.read_text()
    if update:
        golden_update.write_text(REFERENCE, text, str(REFERENCE.relative_to(REPO)))
        print("MIDI-REFERENCE-RESULT failures=0")
        return 0
    now, committed = text.splitlines(), REFERENCE.read_text().splitlines()
    if now != committed:
        diff = list(
            difflib.unified_diff(
                committed, now, "committed", "firmware", n=6, lineterm=""
            )
        )
        print("\n".join(diff[:60]))
        print(
            f"MIDI-REFERENCE FAIL {REFERENCE.relative_to(REPO)} is not what the firmware holds: check why, then "
            "./dbt test --update midi-converter-reference"
        )
        return 1
    print("MIDI-REFERENCE-RESULT failures=0")
    return 0


if __name__ == "__main__":
    sys.exit(main())
