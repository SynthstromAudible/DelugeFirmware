"""Builds and runs the specs with Robin and compares them with CMake's.

Usage: check_specs.py [--arm] [--cmake <build folder> | --no-cmake] [--flags-only | --no-run] [--robin <program>] [--jobs <number>]
"""

import collections
import concurrent.futures
import json
import re
import subprocess
import sys
from pathlib import Path
from xml.etree import ElementTree

import common
from common import ROOT, need

MAC = sys.platform == "darwin"
ARM = "--arm" in sys.argv
BUILD = "specs-arm" if ARM else "specs-mac" if MAC else "specs"
# The headings of their tables in the README.
DEVICE = "For the device's processor"
SPECS = "For the specs"
# What no test runs.
UNTESTED = (
    ("schema_lock",) if ARM else ("schema_lock", "StarfieldPreview", "RainfallPreview")
)
# The README says why.
FAIL_ON_A_MAC = {"bench_runner_spec", "fault_pattern_spec"}
# The libraries that CMake describes and none of these tests links. The first is for Cargo's tests.
UNUSED = ["region_fill_differential_cc"]
if ARM:
    UNUSED += [
        "deluge_ui_gfx_grid",
        "deluge_base_profile",
        "deluge_base_notify",
        "deluge_storage_sample_convert_cc",
    ]


def tested(robin):
    """The targets that the tests run or name in their arguments, and `UNTESTED`."""
    about = json.loads(robin("query", BUILD).stdout)
    words = [
        word
        for test in about["tests"].values()
        for word in (test["run"], *test["args"])
    ]
    named = {
        name for word in words for name in (word, *re.findall(r"{([\w-]+)}", word))
    }
    return sorted(named & about["targets"].keys() | set(UNTESTED))


def cmake_tests(build, only_names):
    """[(name, command)], but for the test of CMake's own files. For the host's, of the Debug configuration."""
    configuration = [] if ARM else ["-C", "Debug"]
    listed = subprocess.run(
        ["ctest", *configuration, "--show-only=json-v1"],
        cwd=build,
        capture_output=True,
        check=True,
        text=True,
    )
    found = []
    for test in json.loads(listed.stdout)["tests"]:
        # Without a program, it is one that was never built.
        command = test.get("command", [])
        need(
            command or only_names, f"CMake has not built the program of {test['name']}"
        )
        # Those that write a file go through a script.
        given = dict(arg[2:].split("=", 1) for arg in command if arg.startswith("-D"))
        if "PROGRAM" in given:
            command = [
                *filter(None, given.get("EMULATOR", "").split("|")),
                given["PROGRAM"],
            ]
        if test["name"] != "layer_rules":
            found.append((test["name"], command))
    return found


def said_by(command, folder):
    """Whether a test passes, and what it says but for its times."""
    done = subprocess.run(
        command, cwd=folder, capture_output=True, text=True, timeout=1500, check=False
    )
    return done.returncode, re.sub(
        r"\d+(\.\d+)? ?(ms|s|us|seconds)\b", "<time>", done.stdout
    )


def compare_test(build, name, command):
    """How a test says something else than CMake's does, if it does."""

    def ours(arg):
        """The same argument for Robin's build."""
        if not arg.startswith(f"{build}/"):
            return arg.replace(f"{ROOT}/", "")
        # Where CMake's test reads an object, Robin's has a program of the same name.
        of = re.search(r"/CMakeFiles/(\w+)\.dir/", arg)
        return str(ROOT / ".robin/out" / BUILD / (of[1] if of else Path(arg).name))

    mine, other = said_by([ours(arg) for arg in command], ROOT), said_by(command, build)
    # A spec may name the checkout.
    other = other[0], other[1].replace(f"{ROOT}/", "").replace(str(ROOT), ".")
    return (
        None
        if mine == other
        else f"{name} says something else:\n--- Robin's\n{mine}\n--- CMake's\n{other}"
    )


def run_tests(run, robin, readable, scratch):
    """Builds and runs the tests with Robin. Returns {name: whether it passes}, and fails for any that should."""
    scratch.mkdir(parents=True, exist_ok=True)
    results = scratch.resolve() / f"{BUILD}.xml"
    results.unlink(missing_ok=True)
    done = robin("test", BUILD, "--junit", str(results))
    if done.returncode != 0 and results.exists():
        for case in ElementTree.parse(results).getroot().iter("testcase"):
            if case.find("failure") is not None:
                print(f"{case.get('name')} failed:", *case.itertext(), sep="\n")
    if not results.exists():
        # The build failed, at the first thing that is wrong. Another go, for all the programs of these tests, names
        # the rest.
        said = readable(done.stdout)[-100:]
        asked = run("query", BUILD)
        if asked.returncode == 0:
            about = json.loads(asked.stdout)
            runs = {test["run"] for test in about["tests"].values()}
            programs = sorted(runs & about["targets"].keys())
            said += ["", "with --keep-going:"]
            said += readable(
                robin(
                    "build", "--keep-going", *(f"{BUILD}:{name}" for name in programs)
                ).stdout
            )[-300:]
        else:
            # There are sources that cannot be scanned. This goes on after those.
            said += ["", "robin compdb:"]
            said += readable(run("compdb", BUILD, apart=False).stdout)[-300:]
        need(False, "robin test:\n" + "\n".join(said))
    cases = ElementTree.parse(results).getroot().iter("testcase")
    ours = {case.get("name"): case.find("failure") is None for case in cases}
    failed = {name for name, passed in ours.items() if not passed}
    unknown = failed - (FAIL_ON_A_MAC if MAC else set())
    missing = common.missing_tests(run, BUILD, ours)
    need(not missing, f"{len(ours)} tests ran, and these did not: {missing}")
    need(not unknown, f"these failed: {sorted(unknown)}")
    need(done.returncode == 0 or failed, f"robin test:\n{done.stdout[-8000:]}")
    print(
        f"{len(ours) - len(failed)} tests pass"
        + (f", known to fail: {sorted(failed)}" if failed else "")
    )
    return ours


def main():
    parser = common.arguments(__doc__)
    parser.add_argument(
        "--arm",
        action="store_true",
        help="the tests for the device's processor, in an emulator",
    )
    parser.add_argument(
        "--cmake",
        type=Path,
        help="CMake's build (default: build/test-host or test-arm)",
    )
    parser.add_argument(
        "--no-cmake", action="store_true", help="only build and run the tests"
    )
    parser.add_argument(
        "--flags-only",
        action="store_true",
        help="CMake's build is only configured: compare no output",
    )
    parser.add_argument(
        "--no-run",
        action="store_true",
        help="build the tests but run none, for CI, where CMake's run; implies --flags-only",
    )
    options = parser.parse_args()
    options.flags_only |= options.no_run
    run = common.Robin(options)

    def readable(text):
        """The lines of `text` but for the commands."""
        return [
            line[:1000]
            for line in text.splitlines()
            if not re.match(r"\S*clang\+\+ ", line)
        ]

    def robin(*args):
        return run(*args, "-j", run.jobs, apart=False)

    if options.no_run:
        done = robin(
            "build", "--keep-going", *(f"{BUILD}:{name}" for name in tested(run))
        )
        said = "\n".join(readable(done.stdout)[-300:])
        need(done.returncode == 0, f"robin build:\n{said}")
        ours = json.loads(run("query", BUILD).stdout)["tests"].keys()
        print(f"the programs of {len(ours)} tests build")
    else:
        ours = run_tests(run, robin, readable, options.scratch)
    rest = robin("build", *(f"{BUILD}:{name}" for name in UNTESTED))
    need(rest.returncode == 0, f"robin build:\n{rest.stdout[-8000:]}")

    if not options.no_cmake:
        build = (
            options.cmake or ROOT / ("build/test-arm" if ARM else "build/test-host")
        ).resolve()
        common.configured(build)
        targets = common.queried(run, BUILD, tested(run))
        theirs = common.cmake_commands(build, UNUSED)
        common.compare_flags(
            common.commands_of(targets), theirs, [SPECS, DEVICE] if ARM else [SPECS]
        )
        common.compare_generated(build, targets)
        theirs = cmake_tests(build, options.flags_only)
        # Where two programs have a spec of one name, CMake has two tests of that name.
        names = collections.Counter(name.split(".")[-1] for name in ours)
        listed = collections.Counter(name for name, _ in theirs)
        differ = (names - listed) | (listed - names)
        need(not differ, f"only one has {sorted(differ)}")
        if not options.flags_only:
            # The second is another script here.
            programs = [
                test
                for test in theirs
                if test[0] not in ("layers", "sample_convert_neon")
            ]
            with concurrent.futures.ThreadPoolExecutor(
                options.jobs // (2 if ARM else 4) or 1
            ) as pool:
                found = pool.map(lambda test: compare_test(build, *test), programs)
                wrong = [text for text in found if text]
            need(not wrong, "\n".join(text[:4000] for text in wrong))
            print(f"{len(programs)} tests say what CMake's do")
    print("all checks passed")


if __name__ == "__main__":
    main()
