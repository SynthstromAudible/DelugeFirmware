"""The arrangement-take-launches gate: a session recorded into the arrangement while clips launch and stop.

`render_song` plays the generated song RS_ARRANGE_TAKE recording the session into the arrangement from the start
(RENDER_ARRANGE_RECORD=1) and toggles session clips at set blocks
(RENDER_LAUNCH): the render launches or stops each at its next quantised point, beginning or ending its take's instance
on the render. The scenario prints:
    RS-TAKE-INSTANCE  every output's arrangement instances after the run: start, length, clip. Byte-compared with the
                      baseline, which was recorded on code from before a take's instances went through the take's
                      working copy, so it holds the instances the app made before that change.
    RS-TAKE           each take's length and lanes, as arrangement-take compares them.
    RS-TAKE-UNDO/UNDONE/REDO/REDONE  the take undone and redone (RENDER_UNDO_TAKE=1), and the instances after each.
    RS-PCM            the rendered output, against the baseline's.
    RS-SONGLANE-*     the song's own lanes before the take, after it, undone and redone: undone must equal before (the
                      take's undo restores the automation it trimmed, a fix the baseline's code lacked), redone after.
    RS-INSTANCE-WRITES  no take instance found no room; the record operations the render ended itself, reported.

`./dbt test --update arrangement-take-launches` records the baseline
(tests/golden/arrangement_take_launches/RS_ARRANGE_TAKE_AUTOMATED.txt) from a run whose other checks all passed. The
baseline holds the RS-TAKE-INSTANCE, RS-TAKE, RS-TAKE-UNDO/REDO and RS-PCM lines; the song-lane lines are checked
against each other, not against it.

Gate arrangement-take-launches:
    a take recorded into the arrangement while clips launch and stop must leave every output's instances, every take's
    lanes and the rendered output as its baseline has them, and the render must write no arrangement instance itself
"""

import importlib.util
from pathlib import Path

import golden_update


def _load_sibling(name: str):
    spec = importlib.util.spec_from_file_location(
        name, Path(__file__).with_name(f"{name}.py")
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


render_song = _load_sibling("render_song")

SONG = "RS_ARRANGE_TAKE_AUTOMATED"
BASELINE = Path("tests/golden/arrangement_take_launches") / f"{SONG}.txt"


def _pcm_line(pcm: bytes) -> str:
    record = render_song._pcm_record(pcm)
    return f"RS-PCM sha256={record['sha256']} frames={record['frames']} peak={record['peak']} rms_db={record['rms_db']}"


def run(gate):
    env = render_song._generate(gate, SONG)
    if env is None:
        return
    pcm_path = gate.tmp / "out.pcm"
    env["RENDER_PCM_OUT"] = str(pcm_path)
    result = gate.run(env=env)
    if not gate.require_standard(result):
        return
    gate.show(result)
    if not result.starting("RS-LAUNCH "):
        gate.fail("RS-LAUNCH — no clip was toggled: the gate launches nothing")
    instances = result.starting("RS-TAKE-INSTANCE ")
    takes = result.starting("RS-TAKE ")
    undo = [
        line
        for prefix in (
            "RS-TAKE-UNDO ",
            "RS-TAKE-UNDONE ",
            "RS-TAKE-REDO ",
            "RS-TAKE-REDONE ",
        )
        for line in result.starting(prefix)
    ]
    before = [
        line.split(" ", 1)[1]
        for line in result.starting("RS-SONGLANE-BEFORE ")
        if " n=" not in line
    ]
    taken = [
        line.split(" ", 1)[1]
        for line in result.starting("RS-SONGLANE-TAKEN ")
        if " n=" not in line
    ]
    undone = [
        line.split(" ", 1)[1]
        for line in result.starting("RS-SONGLANE-UNDONE ")
        if " n=" not in line
    ]
    redone = [
        line.split(" ", 1)[1]
        for line in result.starting("RS-SONGLANE-REDONE ")
        if " n=" not in line
    ]
    # The take's undo puts back the song's own automation the take trimmed from its start (D-take-undo: the code
    # before the take's working copy left it trimmed); its redo trims it again.
    if not before:
        gate.fail(
            "RS-SONGLANE — no song-lane lines: the undo checks would hold vacuously"
        )
    if not golden_update.updating(gate.env):
        if undone != before:
            gate.fail(
                "RS-SONGLANE-UNDONE — undoing the take did not restore the song's lanes it trimmed"
            )
        if redone != taken:
            gate.fail(
                "RS-SONGLANE-REDONE — redoing the take did not leave the song's lanes as the take did"
            )
    pcm = pcm_path.read_bytes() if pcm_path.exists() else b""
    observed = instances + takes + undo + [_pcm_line(pcm)]
    baseline_path = gate.root / BASELINE
    if golden_update.updating(gate.env):
        if not gate.failures:
            golden_update.write_text(
                baseline_path, "\n".join(observed) + "\n", str(BASELINE), env=gate.env
            )
        return
    if not baseline_path.exists():
        gate.fail(
            f"RS-TAKE-INSTANCE — no baseline at {BASELINE}; ./dbt test --update arrangement-take-launches records one"
        )
        return
    expected = baseline_path.read_text().splitlines()
    if observed != expected:
        for want, got in zip(expected, observed):
            if want != got:
                gate.fail(
                    f"RS-TAKE-INSTANCE/RS-TAKE/RS-PCM — first difference: baseline `{want}`, run `{got}`"
                )
                break
        else:
            gate.fail(
                f"RS-TAKE-INSTANCE — {len(observed)} lines, the baseline {len(expected)}"
            )
