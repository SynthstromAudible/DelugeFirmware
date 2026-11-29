"""The arrangement-take-launches gate: a session recorded into the arrangement while clips launch and stop.

`render_song` plays the generated song RS_ARRANGE_TAKE recording the session into the arrangement from the start
(RENDER_ARRANGE_RECORD=1) and toggles session clips at set blocks
(RENDER_LAUNCH): the render launches or stops each at its next quantised point, beginning or ending its take's instance
on the render. The scenario prints:
    RS-TAKE-INSTANCE  every output's arrangement instances after the run: start, length, clip. Byte-compared with the
                      baseline, which was recorded on code from before a take's instances went through the take's
                      working copy, so it holds the instances the app made before that change.
    RS-TAKE           each take's length and lanes, as arrangement-take compares them.
    RS-PCM            the rendered output, against the baseline's.
    RS-INSTANCE-WRITES  the render wrote no arrangement instance itself, and no take instance found no room.

`./dbt test --update arrangement-take-launches` records the baseline
(tests/golden/arrangement_take_launches/RS_ARRANGE_TAKE.txt) from a run whose other checks all passed.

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

SONG = "RS_ARRANGE_TAKE"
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
    pcm = pcm_path.read_bytes() if pcm_path.exists() else b""
    observed = instances + takes + [_pcm_line(pcm)]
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
