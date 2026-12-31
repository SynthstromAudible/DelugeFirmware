"""The time stretcher's coverage profile for scripts/tasks/source_coverage.sh: its scope and the runs that count.

The runs are golden-synth (narrowed by the caller's RENDER_PRESET_FILTER, if set) and every render-song gate whose
output is compared with tests/golden/render/songs.json, against the instrumented binary, through the gates' own checks.
Each gate profiles into its own directory under the `recorded` pool; a song gate's dry-twin and unswitched renders, which
are only checked to differ, into the `unrecorded` pool, which is not reported. Gates the registry marks `alone` run on
their own after the rest.
"""

import concurrent.futures
import importlib.util
import inspect
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts/tasks"))

# The files reported, by repo-relative path, and the functions of each that are: None for every function (the rewrite's
# own files: the stretcher, the time-stretch and sample-read components, the port and the read lease), else the
# prefixes of the demangled names of the app's functions that drive them: those that call into the stretcher or the read
# head, branch on whether a voice has a stretcher, or keep the hop budget and the culling bypass a hop sets
# (renderWindow starts the budget's routine and stepWindow drives it; setDireness passes bypassCulling to cullVoices).
SCOPE: dict[str, tuple[str, ...] | None] = {
    "src/dsp/fixed/timestretch/stretcher.cppm": None,
    "src/dsp/fixed/timestretch/stretcher.cpp": None,
    "src/dsp/fixed/timestretch/hop_clock.cppm": None,
    "src/dsp/fixed/timestretch/position.cppm": None,
    "src/dsp/fixed/timestretch/mix.cppm": None,
    "src/dsp/fixed/timestretch/context.cppm": None,
    "src/dsp/fixed/timestretch/leases.cppm": None,
    "src/dsp/fixed/timestretch/ratio.cppm": None,
    "src/dsp/fixed/timestretch/perc_fill.cppm": None,
    "src/dsp/fixed/timestretch/stretch_port.cppm": None,
    "src/dsp/fixed/timestretch/cache_tail.cppm": None,
    "src/dsp/fixed/timestretch/crossfade.cppm": None,
    "src/dsp/fixed/timestretch/hop_planner.cppm": None,
    "src/dsp/fixed/timestretch/hop_tuning.cppm": None,
    "src/dsp/fixed/timestretch/perc_analysis.cppm": None,
    "src/dsp/fixed/timestretch/waveform_aligner.cppm": None,
    "src/dsp/fixed/head_search/waveform_search.cppm": None,
    "src/dsp/fixed/sample_read/frame_source.cppm": None,
    "src/dsp/fixed/sample_read/gather.cppm": None,
    "src/dsp/fixed/sample_read/loop_type.cppm": None,
    "src/dsp/fixed/sample_read/mixed_in.cppm": None,
    "src/dsp/fixed/sample_read/native_quads.cppm": None,
    "src/dsp/fixed/sample_read/quad_mix.cppm": None,
    "src/dsp/fixed/sample_read/read_head.cppm": None,
    "src/dsp/fixed/sample_read/stage.cppm": None,
    "src/dsp/fixed/sample_read/stage.cpp": None,
    "src/deluge/model/voice/voice_sample_stretch_port.cpp": None,
    "src/deluge/model/sample/sample_read_lease.cpp": None,
    "src/deluge/model/clip/audio_clip.cpp": (
        "AudioClip::processCurrentPos(",
        "AudioClip::resumePlayback(",
        "AudioClip::render(",
        "AudioClip::getLoopingType(",
        "AudioClip::getCullImmunity(",
    ),
    "src/deluge/model/sample/sample.cpp": (
        "Sample::fillPercCache(",
        "Sample::perc_at(",
    ),
    "src/deluge/model/voice/voice_sample.cpp": (
        "VoiceSample::beenUnassigned(",
        "VoiceSample::noteOn(",
        "VoiceSample::endTimeStretching(",
        "VoiceSample::fudgeTimeStretchingToAvoidClick(",
        "VoiceSample::weShouldBeTimeStretchingNow(",
        "VoiceSample::render(",
        "VoiceSample::sampleZoneChanged(",
        "VoiceSample::getPlaySample(",
        "VoiceSample::attemptLateSampleStart(",
        "VoiceSample::lease(",
        "VoiceSample::readFacts(",
        "VoiceSample::loopStartFrame(",
        "VoiceSample::setupClusersForInitialPlay(",
        "VoiceSample::changeClusterIfNecessary(",
        "VoiceSample::reassessReassessmentLocation(",
        "VoiceSample::getPlayByteLowLevel(",
        "VoiceSample::unassignAllReasons(",
    ),
    "src/deluge/processing/engines/audio_engine.cpp": (
        "AudioEngine::solicitStretcher(",
        "AudioEngine::stretcherUnassigned(",
        "AudioEngine::(anonymous namespace)::renderWindow(",
        "AudioEngine::(anonymous namespace)::stepWindow(",
        "AudioEngine::setDireness(",
        "AudioEngine::cullVoices(",
    ),
    "src/instruments/classic/audio/sources/sample.cpp": (
        "deluge::instruments::classic::audio::sources::detail::PitchUndo::ratio(",
    ),
}
# The pools source_coverage.sh reports: only renders compared with a record count.
POOLS = ("recorded",)
# The record the render-song gates compare their output with: a gate that names it in its baseline pins what it plays.
SONG_RECORDS = "tests/golden/render/songs.json"
# The basenames of the outputs render_song.py writes for renders it does not compare with a record.
UNRECORDED = ("dry.pcm", "unswitched.pcm")
# The harness functions run() patches or calls that are no API of theirs, with the parameters it relies on.
GATE_RUN_PARAMETERS = ["self", "scenario", "env", "timeout"]
ENVIRONMENT_PARAMETERS = ["root", "h", "products"]


def load_task_test():
    """scripts/tasks/task-test.py as a module (its name is no identifier)."""
    spec = importlib.util.spec_from_file_location(
        "task_test", ROOT / "scripts/tasks/task-test.py"
    )
    task_test = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(task_test)
    return task_test


def check_seams(scenario_gate, task_test) -> None:
    """Raise RuntimeError unless scenario_gate.Gate.run and task-test.py's _environment are there with the parameters
    run() relies on: it replaces the first to profile each run, and calls the second for each gate's environment."""
    seams = (
        (
            "scenario_gate.Gate.run",
            getattr(getattr(scenario_gate, "Gate", None), "run", None),
            GATE_RUN_PARAMETERS,
        ),
        (
            "task-test.py's _environment",
            getattr(task_test, "_environment", None),
            ENVIRONMENT_PARAMETERS,
        ),
    )
    for name, function, wanted in seams:
        if function is None:
            raise RuntimeError(
                f"coverage_profiles/stretcher.py: {name} is gone; run() patches or calls it"
            )
        got = list(inspect.signature(function).parameters)
        if got != wanted:
            raise RuntimeError(
                f"coverage_profiles/stretcher.py: {name} takes ({', '.join(got)}), not ({', '.join(wanted)}); "
                "update run() to match"
            )


def run(binary: Path, out: Path) -> int:
    import harness_registry as hr
    import scenario_gate
    import test_builds as tb

    task_test = load_task_test()
    check_seams(scenario_gate, task_test)

    for pool in ("recorded", "unrecorded"):
        for old in (out / "profraw" / pool).rglob("*.profraw"):
            old.unlink()
    products = tb.products(ROOT)
    entries = [
        h
        for h in hr.load_registry(ROOT)
        if h.builds == ["golden-vt-render"]
        and h.status == "gate"
        and (
            h.name == "golden-synth"
            or (h.scenario == "render_song" and SONG_RECORDS in h.baseline)
        )
    ]
    gate_run = scenario_gate.Gate.run

    def profiled_run(self, scenario=None, env=None, timeout=None):
        env = dict(env or {})
        unrecorded = Path(env.get("RENDER_PCM_OUT", "")).name in UNRECORDED
        pool = (
            out / "profraw" / ("unrecorded" if unrecorded else "recorded") / self.name
        )
        # %c writes as the counters count, since the harness ends with a bare exit_group and no at-exit write runs;
        # %8m merges every process into a pool of files, where %p would let a process whose pid was reused overwrite
        # an earlier one's profile.
        env["LLVM_PROFILE_FILE"] = str(pool / "cov-%c%8m.profraw")
        return gate_run(self, scenario, env, timeout)

    scenario_gate.Gate.run = profiled_run

    def one(h):
        with (out / f"gates.{h.name}.log").open("w") as log:
            env = task_test._environment(ROOT, h, products)
            return h.name, scenario_gate.run_gate(ROOT, h, env, binary, log)

    # golden-synth runs its cases in parallel itself; the songs run one gate at a time each, a few at once. A gate the
    # registry marks `alone` measures real time or loads the machine, so it runs by itself afterwards, as ./dbt test
    # runs it.
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        results = list(pool.map(one, [h for h in entries if not h.alone]))
    results += [one(h) for h in entries if h.alone]
    results.sort()
    failed = [name for name, ok in results if not ok]
    with (out / "gates.log").open("w") as log:
        for name, ok in results:
            print(f"{name}: {'PASS' if ok else 'FAIL'}", file=log)
            log.write((out / f"gates.{name}.log").read_text())
    print(
        f"coverage gates: {len(results) - len(failed)} passed, {len(failed)} failed {failed}"
    )
    return 1 if failed else 0
