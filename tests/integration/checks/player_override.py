"""The player-override gate: a knob turned over a kit row's automation while playing overrides it in the row's player.

`render_song` plays the generated song RS_ARRANGE_TAKE (an automated synth, kit and audio clip, a bar each), automates
the session kit clip's first row's low-pass cutoff early on (RENDER_SOURCE_EDIT) and then turns that row's cutoff knob
while playing, not recording (RENDER_KNOB `row`): over the lane's nodes the knob overrides them until a node, which the
lane's snapshot does not hold and reaches the row's player as a command. The scenario prints:
    RS-KNOB            each turn, whether its Edit applied, and the value the row's player plays at once.
    RS-PLAYER-MANAGERS the lanes a manager stepped or ticked in a set a player plays: the scenario fails a run with any.

Gate player-override:
    a knob turned over a kit row's automation while playing overrides it in the row's player: every knob turn applies
    and the row's player plays its value at once (RS-KNOB), and no manager steps the row's sets (RS-PLAYER-MANAGERS)
"""

import importlib.util
from pathlib import Path

from scenario_gate import int_field


def _load_sibling(name: str):
    spec = importlib.util.spec_from_file_location(
        name, Path(__file__).with_name(f"{name}.py")
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


render_song = _load_sibling("render_song")

SONG = "RS_ARRANGE_TAKE"


def run(gate):
    env = render_song._generate(gate, SONG)
    if env is None:
        return
    result = gate.run(env=env)
    if not gate.require_standard(result):
        return
    gate.show(result)
    turns = [line for line in result.starting("RS-KNOB block=") if "row=1" in line]
    if len(turns) != 2:
        gate.fail(f"RS-KNOB — {len(turns)} row knob turns, 2 asked for")
    for line in turns:
        if int_field(line, "applied") != 1:
            gate.fail(f"RS-KNOB — a knob turn's Edit did not apply: {line}")
        elif int_field(line, "played") != int_field(line, "value"):
            gate.fail(
                f"RS-KNOB — the row's player does not play the turn's value: {line}"
            )
    managers = result.starting("RS-PLAYER-MANAGERS steps=")
    if not managers:
        gate.fail("RS-PLAYER-MANAGERS — the scenario printed no manager count")
