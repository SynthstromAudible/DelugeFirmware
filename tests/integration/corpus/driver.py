"""Run a host driver as a golden_vt_render scenario, and get back what its own process would have given.

The drivers here (song_roundtrip, param_record_diff, ...) were once executables of their own. They now run inside
golden_vt_render, on the booted app, as stepped scenarios (tests/integration/scenarios/drivers/driver.h): the
scenario takes the driver's command line from DRV_ARGS, writes its stdout and stderr to the files DRV_OUT and DRV_ERR
name, and prints `DRV-EXIT code=<n>` with the value its main returned. `run()` turns that back into the exit status,
stdout and stderr of the driver's own process, which is what the runners in this directory compare.

A run that ends with no DRV-EXIT line -- the harness aborted, froze or timed out -- comes back with a negative
returncode and the harness's own stderr.

Runs share nothing (each boots its own app on its own in-memory card, and the drivers read songs from the host), so
the sweeps run them `--jobs` at a time with `run_all()`.

Under `./dbt test --update`, a runner records its baselines instead of comparing (golden_update): never run one
re-recording by hand -- the runner builds golden_vt_render first.
"""

import concurrent.futures
import hashlib
import os
import re
import shlex
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
# The golden root: every baseline and fixture a runner reads or records lives under it, in its consumer's directory.
GOLDEN = REPO / "tests/golden"
# golden_update (scripts/tasks): the switch and the writers every runner here records through.
sys.path.insert(0, str(REPO / "scripts" / "tasks"))
import golden_update

EXIT = re.compile(r"^DRV-EXIT code=(-?\d+)$", re.MULTILINE)
# The golden harness's line for reads the render made of a lane or store in the model (lane_publication.h).
RENDER_MODEL_READ = re.compile(r"^RENDER-MODEL-READ n=(\d+)$", re.MULTILINE)
# A value the song's records would play otherwise than the engine (model/topology/track_plays.h)
PLAYS_MISMATCH = re.compile(
    r"^PLAYS-RECORD-AUDIT \S+ mismatch=([1-9]\d*)", re.MULTILINE
)
# A render read of a track's or kit row's plays before anything set them (model/topology/track_plays.h)
PLAYS_UNSEEDED = re.compile(r"^RENDER-PLAYS-UNSEEDED n=([1-9]\d*)$", re.MULTILINE)
# A row's player written or read off the render with the render live (processing/players/row_player.h): printed only
# when there was one
ROW_PLAY_UNHELD = re.compile(r"^ROW-PLAY-UNHELD writes=\d+ reads=\d+$", re.MULTILINE)


def harness_exit(stdout: str, code: int, process_code: int = 0) -> int:
    """@p code, a run's DRV-EXIT, as the harness's own exit checks leave it: 3 where an otherwise passing run's process
    exited non-zero (golden_vt_render exits 3 on any of its checks: `hard_exit` in its main.rs), or where its stdout
    reports a render read of the model, a value its records would play otherwise than the engine, a render read of
    plays nothing set, or a row's player written or read with the render live."""
    model_reads = any(int(n) > 0 for n in RENDER_MODEL_READ.findall(stdout))
    audit_failed = (
        PLAYS_MISMATCH.search(stdout)
        or PLAYS_UNSEEDED.search(stdout)
        or ROW_PLAY_UNHELD.search(stdout)
    )
    if code == 0 and (process_code != 0 or model_reads or audit_failed):
        return 3
    return code


@dataclass
class Result:
    returncode: int
    stdout: str
    stderr: str
    # The process's own exit code: non-zero where the harness's checks failed the run (or it ended abnormally), what
    # ever the driver's verdict, which a runner skipping a song by its DRV-EXIT reads to tell a clean skip
    harness_code: int = 0


def default_binary() -> Path:
    """golden_vt_render where `./dbt test` builds it: CARGO_TARGET_DIR, or build/cargo-harness."""
    target = os.environ.get("CARGO_TARGET_DIR") or str(REPO / "build" / "cargo-harness")
    return (
        Path(target)
        / os.environ.get("GOLDEN_VT_RENDER_TARGET", "")
        / "harness"
        / "golden_vt_render"
    )


# The song corpus the runners read unless told otherwise: the card backup's songs as tools/deluge-upgrade wrote them,
# in the main checkout's estate (a worktree finds its main checkout's). It is the only place the path is named: a
# regenerated corpus is a new dated folder, set here.
UPGRADED_CORPUS = Path(".superpowers/estate/corpus-upgraded-2026-12-15/SONGS")
# Set to 1 to read the card backup's raw XML songs instead: DELUGE_BACKUP's SONGS, else ~/Deluge Backup/SONGS. Forms
# only the upgrader reads are refused there, so a run over it is a load-refusal check, not the gates' corpus.
RAW_XML_OPT_IN = "DELUGE_SONG_CORPUS_RAW"


def main_checkout(repo: Path = REPO) -> Path:
    """The main checkout of `repo`: itself, or for a git worktree (whose .git is a file naming its gitdir) the tree
    that owns the shared git directory. Read from the files, not git, so a bisect's GIT_DIR cannot redirect it."""
    dotgit = repo / ".git"
    if not dotgit.is_file():
        return repo
    gitdir = Path(dotgit.read_text().split("gitdir:", 1)[1].strip())
    gitdir = gitdir if gitdir.is_absolute() else (repo / gitdir)
    commondir = gitdir / "commondir"
    if not commondir.is_file():
        return repo
    return (gitdir / commondir.read_text().strip()).resolve().parent


def raw_xml_corpus() -> str:
    """The card backup's raw XML songs, which only the RAW_XML_OPT_IN run reads."""
    if backup := os.environ.get("DELUGE_BACKUP"):
        return os.path.join(backup, "SONGS")
    return os.path.join(os.path.expanduser("~"), "Deluge Backup", "SONGS")


def corpus_choice() -> tuple[str | None, str]:
    """The song corpus and where it came from: DELUGE_SONG_CORPUS when set, else the raw XML backup when
    RAW_XML_OPT_IN is 1, else the upgraded corpus. The path is None when that directory does not exist."""
    if named := os.environ.get("DELUGE_SONG_CORPUS"):
        return (named if os.path.isdir(named) else None), "DELUGE_SONG_CORPUS"
    if os.environ.get(RAW_XML_OPT_IN) == "1":
        raw = raw_xml_corpus()
        return (
            raw if os.path.isdir(raw) else None
        ), f"raw XML backup, {RAW_XML_OPT_IN}=1"
    upgraded = str(main_checkout() / UPGRADED_CORPUS)
    return (
        upgraded if os.path.isdir(upgraded) else None
    ), "upgraded corpus, the default"


def default_corpus() -> str | None:
    """The song corpus a runner reads when given no --corpus (corpus_choice)."""
    return corpus_choice()[0]


def announce_corpus(corpus: str | None) -> None:
    """Print the corpus a runner is about to read, and where it came from, as `CORPUS <path> (<source>)`."""
    path, source = corpus_choice()
    if not corpus:
        print(f"CORPUS none ({source}: no directory)")
    elif path is not None and os.path.abspath(corpus) == os.path.abspath(path):
        print(f"CORPUS {corpus} ({source})")
    else:
        print(f"CORPUS {corpus} (--corpus)")


def run(
    binary,
    scenario: str,
    args: list[str],
    timeout: float | None = None,
    wrapper: str | list[str] = "",
    direct: bool = False,
) -> Result:
    """Run `scenario` with `args` as its command line, under `wrapper` (an emulator, say) when one is given.

    With `direct`, the driver prints straight to the harness's own streams (DRV_DIRECT), so what it printed before a
    crash survives it; stdout and stderr then also carry the harness's own lines."""
    prefix = shlex.split(wrapper) if isinstance(wrapper, str) else list(wrapper)
    with tempfile.TemporaryDirectory(prefix=f"{scenario}.") as tmp:
        out_path = os.path.join(tmp, "out")
        err_path = os.path.join(tmp, "err")
        env = dict(os.environ)
        env.update(
            {"GOLDEN_SCENARIO": scenario, "DRV_ARGS": "\x1f".join(str(a) for a in args)}
        )
        if direct:
            env["DRV_DIRECT"] = "1"
        else:
            env.update({"DRV_OUT": out_path, "DRV_ERR": err_path})
        try:
            proc = subprocess.run(
                [*prefix, str(binary)],
                env=env,
                capture_output=True,
                text=True,
                errors="replace",
                timeout=timeout,
                check=False,
            )
        except subprocess.TimeoutExpired:
            return Result(-1, "", "TIMEOUT")
        found = EXIT.findall(proc.stdout)
        # The harness's own exit checks (the process's exit code; its lines for the render reaching a lane or store in
        # the model, the records playing a value otherwise than the engine, a row's player reached unheld): the
        # driver's code does not carry them, so the run fails on them here.
        model_reads = RENDER_MODEL_READ.findall(proc.stdout)
        plays_mismatches = PLAYS_MISMATCH.findall(proc.stdout)
        row_play_unheld = ROW_PLAY_UNHELD.findall(proc.stdout)
        if found:
            found.append(
                str(harness_exit(proc.stdout, int(found[-1]), proc.returncode))
            )
        if direct:
            code = int(found[-1]) if found else -2
            return Result(code, proc.stdout, proc.stderr, proc.returncode)
        if not found:
            return Result(
                -2, "", f"no DRV-EXIT (harness exit {proc.returncode})\n{proc.stderr}"
            )

        def read(path: str) -> str:
            try:
                with open(path, encoding="utf-8", errors="replace") as fh:
                    return fh.read()
            except FileNotFoundError:
                return ""

        err = read(err_path)
        if model_reads:
            err += "".join(f"\nRENDER-MODEL-READ n={n}" for n in model_reads)
        if plays_mismatches:
            err += "".join(
                f"\nPLAYS-RECORD-AUDIT mismatch={n}" for n in plays_mismatches
            )
        err += "".join(f"\n{line}" for line in row_play_unheld)
        if proc.returncode != 0:
            err += f"\nHARNESS-EXIT code={proc.returncode}"
        return Result(int(found[-1]), read(out_path), err, proc.returncode)


def default_jobs() -> int:
    """How many runs a sweep makes at once: GOLDEN_SWEEP_JOBS (./dbt test sets it to share the CPUs among the tests it
    runs at once), else one per CPU."""
    try:
        return max(1, int(os.environ["GOLDEN_SWEEP_JOBS"]))
    except (KeyError, ValueError):
        return os.cpu_count() or 1


def map_ordered(fn, items: list, jobs: int = 1):
    """`fn(item)` for each item, `jobs` at a time; yields the results in the order of `items`. The first call goes
    alone, so anything a run sets up once for all the others (the fixture tree the card is filled from) is in place
    before they start."""
    if not items:
        return
    yield fn(items[0])
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        futures = [pool.submit(fn, item) for item in items[1:]]
        for future in futures:
            yield future.result()


def run_all(
    binary,
    scenario: str,
    arg_lists: list[list[str]],
    timeout: float | None = None,
    wrapper: str | list[str] = "",
    jobs: int = 1,
    direct: bool = False,
):
    """`run()` for each argument list, `jobs` at a time (map_ordered); yields the results in order."""
    return map_ordered(
        lambda args: run(binary, scenario, args, timeout, wrapper, direct),
        arg_lists,
        jobs,
    )


def find_songs(corpus: str, name_filter: str = "") -> list[str]:
    """Every song (.XML or .json) under `corpus` whose file name holds `name_filter`, sorted."""
    songs = []
    for root, _dirs, files in os.walk(corpus):
        for n in files:
            if n.lower().endswith((".xml", ".json")) and name_filter in n:
                songs.append(os.path.join(root, n))
    return sorted(songs)


def baseline_diff(
    scenario: str,
    baseline_dir: str,
    songs: list[str],
    argv=None,
    description: str = "",
    require_exit_0: bool = False,
) -> int:
    """For each of `songs` (corpus song names, without extension), run the driver on `<name>.XML` or `.json` in the
    corpus and byte-compare its stdout -- '#' comment lines, which carry the song's absolute path, removed, the rest
    stripped -- with the baseline `<name>.txt` in `baseline_dir`. With `require_exit_0`, a run that does not exit 0
    is a regression too.

    Re-recording (golden_update.updating()), each song the corpus has is recorded instead, as that text plus a
    newline; a run that would be a regression for its exit status, or did not finish, records nothing and fails. A
    song the corpus lacks keeps its baseline. A `.txt` in `baseline_dir` that no song names fails either way: nothing
    would compare it.

    Returns 0, 1 on a regression, a failed recording or nothing compared, or 77 (skip) with no corpus."""
    import argparse

    ap = argparse.ArgumentParser(description=description)
    ap.add_argument("--binary", default=str(default_binary()))
    ap.add_argument("--wrapper", default="")
    ap.add_argument("--corpus", default=default_corpus() or "")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--jobs", type=int, default=default_jobs())
    args = ap.parse_args(argv)
    announce_corpus(args.corpus)
    updating = golden_update.updating()

    def strip_comments(text):
        return "\n".join(
            line for line in text.splitlines() if not line.startswith("#")
        ).strip()

    if not os.path.isdir(args.corpus):
        print("SKIP: no song corpus (DELUGE_SONG_CORPUS)")
        return 77
    on_disk = os.listdir(baseline_dir) if os.path.isdir(baseline_dir) else []
    stray = sorted(
        f[:-4] for f in on_disk if f.endswith(".txt") and f[:-4] not in songs
    )
    if stray:
        print(f"FAIL: baselines no song names: {', '.join(stray)}")
        return 1

    ok = regress = absent = 0
    present = []
    for name in songs:
        song = next(
            (
                os.path.join(args.corpus, name + ext)
                for ext in (".XML", ".json")
                if os.path.isfile(os.path.join(args.corpus, name + ext))
            ),
            None,
        )
        if song is not None:
            present.append((name, song))
        else:
            print(f"ABSENT  {name} (fixture not in corpus)")
            absent += 1
    results = run_all(
        args.binary,
        scenario,
        [[song] for _, song in present],
        args.timeout,
        args.wrapper,
        args.jobs,
    )
    for (name, _), got in zip(present, results):
        path = os.path.join(baseline_dir, name + ".txt")
        actual = strip_comments(got.stdout)
        exited = got.returncode == 0 or not require_exit_0
        if updating:
            if exited and got.returncode >= 0:
                golden_update.write_text(
                    Path(path), actual + "\n", os.path.relpath(path, REPO)
                )
                print(f"OK      {name} (recorded)")
                ok += 1
            else:
                print(f"REGRESS {name} (rc={got.returncode}): nothing recorded")
                if got.stderr.strip():
                    print(f"  stderr:   {got.stderr.strip()!r}")
                regress += 1
            continue
        if not os.path.isfile(path):
            print(f"REGRESS {name}: no baseline (./dbt test --update records it)")
            regress += 1
            continue
        with open(path) as fh:
            expected = fh.read().strip()
        if actual == expected and exited:
            print(f"OK      {name}")
            ok += 1
        else:
            print(f"REGRESS {name} (rc={got.returncode})")
            print(f"  expected: {expected!r}")
            print(f"  actual:   {actual!r}")
            if got.stderr.strip():
                print(f"  stderr:   {got.stderr.strip()!r}")
            regress += 1
    print("=" * 60)
    print(
        f"OK={ok} REGRESS={regress} ABSENT={absent}  (corpus={args.corpus}, {len(songs)} baselines)"
    )
    if ok == 0 and regress == 0:
        print("FAIL: no baseline's song is in the corpus, so nothing was compared")
        return 1
    return 1 if regress else 0


def self_checking_sweep(
    scenario: str, argv=None, description: str = "", legs: tuple[str, ...] = ()
) -> int:
    """Run a self-checking driver over every song in the corpus: exit 0 passes, 1 is a song it cannot load (not this
    driver's concern, so skipped), anything else fails. Each of `legs` must report `LEG-RAN <leg>` in at least one song,
    so a leg no song qualifies for fails rather than passing vacuously. Returns 0, 1 on a failure, when no song loaded or
    when a leg ran nowhere, or 77 (skip) with no songs."""
    import argparse

    ap = argparse.ArgumentParser(description=description)
    ap.add_argument("--binary", default=str(default_binary()))
    ap.add_argument("--wrapper", default="")
    ap.add_argument("--corpus", default=default_corpus() or "")
    ap.add_argument("--filter", default="")
    ap.add_argument("--timeout", type=int, default=120)
    ap.add_argument("--jobs", type=int, default=default_jobs())
    args = ap.parse_args(argv)
    announce_corpus(args.corpus)

    if not os.path.isdir(args.corpus):
        print("SKIP: no song corpus (DELUGE_SONG_CORPUS)")
        return 77
    songs = find_songs(args.corpus, args.filter)
    if not songs:
        print("SKIP: no songs found in corpus")
        return 77

    ok = fail = 0
    results = list(  # read twice: the per-song verdicts, then the legs that ran
        run_all(
            args.binary,
            scenario,
            [[song] for song in songs],
            args.timeout,
            args.wrapper,
            args.jobs,
        )
    )
    for song, r in zip(songs, results):
        rel = os.path.relpath(song, args.corpus)
        if r.returncode == 0:
            print(f"OK      {rel}")
            ok += 1
        elif r.returncode == 1:
            print(f"skip(load) {rel}")
        else:
            print(r.stderr, end="" if r.stderr.endswith("\n") else "\n")
            print(f"FAIL(rc={r.returncode}) {rel}")
            fail += 1
    print("=" * 60)
    print(f"OK={ok} FAIL={fail}  (corpus={args.corpus})")
    if ok == 0:
        print("FAIL: no song in the corpus loaded, so nothing was checked")
        return 1
    unrun = [
        leg for leg in legs if not any(f"LEG-RAN {leg}\n" in r.stdout for r in results)
    ]
    for leg in unrun:
        print(f"FAIL: leg {leg} ran in no song of the corpus")
    return 1 if fail or unrun else 0


# The firmware version a save records, in either of its forms: the JSON key and the XML attribute.
_FIRMWARE_VERSION = re.compile(
    rb'("firmwareVersion"\s*:\s*"|\bfirmwareVersion=")([^"]*)"'
)
_COMPATIBLE_FIRMWARE = re.compile(
    rb'("earliestCompatibleFirmware"\s*:\s*"|\bearliestCompatibleFirmware=")([^"]*)"'
)


def save_digest(saved: bytes) -> str:
    """The sha256 a round-trip fixture records for a save: the save's bytes with the firmware version it records
    emptied, and its earliest compatible firmware where that names the same version (a layered save's), since those
    name the firmware that wrote the file, not what the file holds -- a version bump changes no fixture."""
    found = _FIRMWARE_VERSION.search(saved)
    version = found.group(2) if found else None
    # A layered save's earliest compatible firmware is the one that wrote it, so it moves with the version too; any
    # other floor (an unlayered save's 4.1.0-alpha) says what can read the file, and counts
    normalized = _FIRMWARE_VERSION.sub(rb'\1"', saved)
    if version:
        normalized = _COMPATIBLE_FIRMWARE.sub(
            lambda m: m.group(1) + b'"' if m.group(2) == version else m.group(0),
            normalized,
        )
    return hashlib.sha256(normalized).hexdigest()


if __name__ == "__main__":
    # `driver.py corpus`: the corpus path on one line and its source on the next, for the shell runners.
    if sys.argv[1:] != ["corpus"]:
        sys.exit("usage: driver.py corpus")
    chosen, why = corpus_choice()
    print(chosen or "")
    print(why)
