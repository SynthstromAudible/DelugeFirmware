"""The startup fail-safe gate: none of the fail-safe's file I/O begins on the interaction tier.

Drives the real startup fail-safe. What the checks cover
(tests/integration/scenarios/startup_failsafe_scenario.cpp writes the lines), and why each is separate:
    SF-ORDER    the machine never advances past the canary write without a terminal answer, and the canary is on the
                card before the load is allowed to proceed.
    SF-TIER     that no fail-safe file operation ran on the interaction tier. This is the evidence.
    SF-CHANNEL  that the async arm was executed, not merely compiled. Required non-zero: a channel that is compiled but
                never runs would otherwise leave this gate green.
    SF-ILLEGAL  that no fail-safe operation was refused for want of a legal place to run.
    SF-GIVEUP   with the channel holding the machine's first request far past the stall bound, the machine gives up:
                exactly one refused operation, no canary written, no interaction-tier I/O, finished within its bound.

The fail-safe's happy path ends in a song load (songLoader.beginLoad), and this harness has no UI stack, so the
scenario drives the song-missing path instead: the canary creation, the existence checks and the cleanup unlink, then a
return before the UI. Which tier those run on does not depend on which branch reached them.

The registry entry requires each marker and the result line; this module adds SF-CHANNEL's non-zero count.

Gate startup-failsafe:
    no file operation in the startup song fail-safe may begin on the interaction tier. SF-TIER is the evidence, required
    zero: it is the only check that shows which tier the fail-safe's I/O ran on. SF-CHANNEL is required non-zero,
    because a channel that is compiled but never runs would otherwise leave this gate green. The fail-safe's happy path
    ends in openUI and this harness has no UI stack, so the scenario drives the song-missing path: the canary creation,
    the existence checks and the cleanup unlink, then a return before the UI. Which tier those run on does not depend on
    which branch reached them.
"""

from scenario_gate import count_field, field


def check(gate, run):
    served = count_field(run.first("SF-CHANNEL "), "served")
    if not served:
        gate.fail(
            f"SF-CHANNEL served={field(run.first('SF-CHANNEL '), 'served') or 'none'}: "
            "the byte channel served nothing, so the async arm never ran"
        )
        return
    gate.say(
        "PASS — no startup fail-safe I/O ran on the interaction tier, and the byte channel served"
    )
    gate.say(f"       {served} operation(s)")
