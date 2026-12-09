"""The session-overdub gate: a pending overdub armed by the loop command, recorded, its next made by the render, undone
and redone.

`render_song` plays the generated song RS_ARRANGE_TAKE in the session with its synth clip current and armed for
recording (RENDER_OVERDUB=<arm>:<undo>:<redo>). At <arm> the MIDI loop command for continuous layering arms a pending
overdub below the clip; at the clip's loop end the render begins recording into it and makes the next overdub. A MIDI
keyboard plays a note every 50 blocks from <arm>, recorded into what records. At <undo> and <redo> the undo and redo
buttons are pressed. The scenario prints:
    RS-OVERDUB      the session list when the overdub is armed, when its recording began, after the undo and the redo,
                    and at the end: each clip's place, type, whether it is a pending overdub, recording, active, its
                    length and its notes (no ids: they are minted). Byte-compared with the baseline.
    RS-PCM          the rendered output, against the baseline's.
    RS-UNDO-RENDER  undo steps opened or closed on the render: none.
    RS-OVERDUB-CHANNEL  overdubs the render made, and clips listed before the commit: none listed early.
    RS-OVERDUB-SPARE    the render's overdubs that found no staged spare: none.

`./dbt test --update session-overdub` records the baseline (tests/golden/session_overdub/RS_SESSION_OVERDUB.txt)
from a run whose other checks all passed, instead of comparing with it.

Gate session-overdub:
    a pending overdub armed by the MIDI loop command, recorded with continuous layering (the render making the next
    overdub) and undone and redone, must leave the session list and the rendered output as its baseline's
    (tests/golden/session_overdub): each clip's place, kind, recording and active state, length and notes after arming,
    after recording began, after the undo, after the redo and at the end (RS-OVERDUB), and the output (RS-PCM); the
    render opens and closes no undo step (RS-UNDO-RENDER calls=0 closes=0), lists no clip itself
    (RS-OVERDUB-CHANNEL listed_early=0) and finds a staged spare for each overdub it begins (RS-OVERDUB-SPARE missed=0)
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

SONG = "RS_ARRANGE_TAKE"
BASELINE = Path("tests/golden/session_overdub") / "RS_SESSION_OVERDUB.txt"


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
    for prefix, want in (
        ("RS-UNDO-RENDER ", "calls=0"),
        ("RS-UNDO-RENDER ", "closes=0"),
        ("RS-OVERDUB-CHANNEL ", "listed_early=0"),
        ("RS-OVERDUB-SPARE ", "missed=0"),
    ):
        lines = result.starting(prefix)
        if not lines or want not in lines[-1].split():
            gate.fail(
                f"{prefix.strip()} — want {want}, run `{lines[-1] if lines else 'nothing'}`"
            )
    pcm = pcm_path.read_bytes() if pcm_path.exists() else b""
    observed = result.starting("RS-OVERDUB ") + [_pcm_line(pcm)]
    baseline_path = gate.root / BASELINE
    if golden_update.updating(gate.env):
        if not gate.failures:
            golden_update.write_text(
                baseline_path, "\n".join(observed) + "\n", str(BASELINE), env=gate.env
            )
        return
    if not baseline_path.exists():
        gate.fail(
            f"RS-OVERDUB — no baseline at {BASELINE}; ./dbt test --update session-overdub records one"
        )
        return
    expected = baseline_path.read_text().splitlines()
    if observed[:-1] != expected[:-1]:
        for want, got in zip(expected, observed):
            if want != got:
                gate.fail(
                    f"RS-OVERDUB — first difference: baseline `{want}`, run `{got}`"
                )
                break
        else:
            gate.fail(
                f"RS-OVERDUB — {len(observed) - 1} lines, the baseline {len(expected) - 1}"
            )
    if observed[-1] != expected[-1]:
        gate.fail(
            f"RS-PCM — the rendered output changed: baseline `{expected[-1]}`, run `{observed[-1]}`"
        )
