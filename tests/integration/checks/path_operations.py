"""The path-operations gate: SysEx path requests, the browser's folder creation, and deleting a file from a browser.

What the checks cover (tests/integration/scenarios/path_operations_scenario.cpp writes the lines), and why each is
separate:
    PO-SYSEX     that the protocol still answers. A real request for each covered verb must produce its ^verb reply,
                 captured from a loopback MIDICable rather than inferred from the filesystem -- asserting the effect
                 alone would pass for a request path that stopped replying, which is exactly what deferring a reply
                 risks.
    PO-MKDIRALL  that a nested path with all three segments missing is created by one request, and that a second
                 creation of an existing path is success rather than EXISTS.
    PO-DELETE    that a file deleted from a browser goes through the byte channel: the delete is still pending a step
                 after the menu accepts it, the file still listed meanwhile, and then it is gone from the card and the
                 listing.
    PO-DELETE-ABSENT
                 that deleting a listed file already gone from the card ends as missing, not removed, and a plain file
                 stays listed, as it always has.
    PO-DELETE-STALL
                 that a delete the channel never answers ends as failed, with the file still listed and the menu
                 closed.
    PO-MKFOLDER  that CREATE FOLDER from the save browser makes its folder through the byte channel, input held while
                 it is made, and goes into it.
    PO-LISTING-MOUNT
                 that the save browser lists from an unmounted card, the mount edge reaching storage exactly once.
    PO-LISTING-STALL
                 that a save browser whose opening listing the channel never answers shows one card error and closes.
    PO-TIER      that no browser folder creation or delete ran on the interaction tier.
    PO-ILLEGAL   that no folder creation or delete was refused for want of a legal place to run.
    PO-CHANNEL   that the async arm was executed. Required non-zero: smsysex's tier count reads zero whichever arm
                 carries it, so this counter is the whole of its evidence.
    TIER-SYNC-PROBE
                 the tier meter's positive control: the scenario makes one synchronous open after boot on the
                 interaction tier, and the meter must count exactly one. Without it, a meter that sees nothing and a
                 clean tree read the same.

The registry entry requires each marker and the result line; this module adds PO-CHANNEL's non-zero count and the
probe.

Gate path-operations:
    real SysEx path requests must still get their ^verb replies, a nested path with every segment missing must be
    created by one request and a second creation of an existing path must succeed, no browser folder creation or delete
    may begin on the interaction tier, and a file deleted from a browser must go through the byte channel. Replies are
    captured from a loopback MIDICable rather than inferred from the filesystem: asserting the effect alone would pass
    for a request path that stopped replying, which is exactly what deferring a reply risks. PO-CHANNEL carries more
    weight here than on any other gate -- PO-TIER counts only browser operations, so for the SysEx requests the served
    count is the whole of their evidence. The delete stages drive the song save browser's delete menu, which the browser
    host's deleter performs, listing PO_TEST/DELETE: PO-DELETE requires the removal pending on the byte channel, the
    file still listed meanwhile, and then the file gone from the card and the list; PO-DELETE-ABSENT requires a listed file
    already gone to end as missing and stay listed; PO-DELETE-STALL requires a removal the channel never answers to end
    as failed with the file listed and the menu closed. PO-QUEUE (sysex_queue_drains) requires three `ping` requests
    queued before any of them is handled -- as three messages arriving within one midi-routine run would be -- to all
    still be answered, one per run, in the order they arrived.
"""

from scenario_gate import count_field, field


def check(gate, run):
    served = count_field(run.first("PO-CHANNEL "), "served")
    if not served:
        gate.fail(
            f"PO-CHANNEL served={field(run.first('PO-CHANNEL '), 'served') or 'none'}: "
            "the byte channel served nothing, so the async arm never ran"
        )
        return
    probes = [field(line, "n") or "" for line in run.starting("TIER-SYNC-PROBE ")]
    if probes != ["1"]:
        found = "\n".join(probes) or "none"
        gate.fail(
            f"TIER-SYNC-PROBE — n={found}; the meter did not count the scenario's one synchronous open"
        )
        return
    gate.say(
        "PASS — the protocol replied, browser deletes went through the byte channel, no browser folder creation or"
    )
    gate.say(
        f"       delete ran on the interaction tier, and the byte channel served {served} operation(s)"
    )
