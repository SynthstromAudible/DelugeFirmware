"""Builds the app for a computer with Robin, links the simulator golden_vt_render and runs its gates.

Usage: check_app.py [--build <name>] [--cmake <build folder> | --no-cmake] [--robin <program>] [--jobs <number>]
                    [<gate> ...]

Without the names of gates, it runs those of the tier `pr`, or all if there are none of those.
"""

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import common
from common import ROOT, need

# For each build, the simulator that test_builds.py makes with CMake's of the same name, where that is, and the
# README's tables of its flags. The last is only built: running it takes a Rust standard library with ThreadSanitizer.
SIMDE = ["For the app", "For the app with SIMDe"]
BUILDS = {
    "host-app": ("golden-vt-render", "build/host-app", SIMDE),
    "host-app-arm": ("golden-vt-render-arm", "build/host-app-arm", ["For the app"]),
    "host-app-asan": ("golden-vt-render-asan", "build/host-app-asan", SIMDE),
    "host-app-cov": ("golden-vt-render-cov", "build/coverage/host-app", SIMDE),
    "host-app-tsan": (None, "build-embassy-hostapp-tsan", SIMDE),
}

# Gates that fail with CMake's build too. The README says why.
FAIL = {"app-asan-preset-load", "app-asan-ui-scenes-spec"}


def place_objects(build):
    """Some specs read the app's objects, to see what they refer to. Puts them where CMake would, by their sources."""
    folder = ROOT / ".robin/out/objects"
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    listed = json.loads(
        (ROOT / ".robin/out" / build / "host_app.link.json").read_text()
    )
    [archive] = [
        ROOT / a["path"] for a in listed["archives"] if a["target"] == "deluge_app"
    ]
    subprocess.run(["ar", "x", str(archive)], cwd=folder, check=True)
    for path in list(folder.iterdir()):
        name = path.name.replace("__", "/").removeprefix("src/deluge/")
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        path.rename(folder / name)


def link(build, product):
    """Builds golden_vt_render with Cargo, as test_builds.py does but with Robin's libraries. Returns where it is."""
    sys.path.insert(0, str(ROOT / "scripts/tasks"))
    import test_builds

    simulator = test_builds.products(ROOT)[product]
    environment = {
        **os.environ,
        "CARGO_TARGET_DIR": str(ROOT / test_builds.SHARED_TARGET_SUBDIR),
        "DELUGE_HOSTAPP_LINK_LIST": str(
            ROOT / ".robin/out" / build / "host_app.link.json"
        ),
    }
    for step in simulator.steps(ROOT):
        done = subprocess.run(
            step.argv,
            cwd=step.cwd,
            env=environment | step.env,
            capture_output=True,
            text=True,
            errors="replace",
            check=False,
        )
        need(done.returncode == 0, f"{' '.join(step.argv)}:\n{done.stderr[-8000:]}")
    return simulator.outputs(ROOT)[0]


def run_gates(product, names, jobs, log):
    """Runs the gates `names` of the simulator `product`, as `./dbt test` does."""
    import harness_registry

    registry = harness_registry.load_registry(ROOT)
    gates = [
        gate
        for gate in registry
        if gate.builds == [product] and gate.runner == "scenario"
    ]
    always = [
        gate.name
        for gate in gates
        if gate.status == "gate" and set(gate.requires) <= {"clang-asan"}
    ]
    names = (
        names
        or [gate.name for gate in gates if gate.name in always and gate.tier == "pr"]
        or always
    )
    unknown = set(names) - {gate.name for gate in gates}
    need(names and not unknown, f"{product} has no gate {sorted(unknown)}")
    command = [
        sys.executable,
        "scripts/tasks/task-test.py",
        "--prebuilt",
        "--jobs",
        str(jobs),
        *names,
    ]
    # Where this is set, the runner looks for the simulator there.
    environment = {
        name: value for name, value in os.environ.items() if name != "CARGO_TARGET_DIR"
    }
    done = subprocess.run(
        command,
        cwd=ROOT,
        env=environment,
        capture_output=True,
        text=True,
        errors="replace",
        check=False,
    )
    log.parent.mkdir(parents=True, exist_ok=True)
    log.write_text(done.stdout + done.stderr)
    passed = set(re.findall(r"^([\w-]+): PASS$", done.stdout, re.MULTILINE))
    failed = set(names) - passed
    need(done.returncode == 0 or failed, f"task-test.py failed; see {log}")
    need(failed <= FAIL, f"these gates failed: {sorted(failed - FAIL)}; see {log}")
    print(
        f"{len(passed)} gates pass"
        + (f", known to fail: {sorted(failed)}" if failed else "")
    )


def measure(program):
    """Runs one scenario with the simulator that measures coverage, and sees whether it did."""
    profile = ROOT / "build/coverage/one.profraw"
    environment = {
        **os.environ,
        "GOLDEN_SCENARIO": "scenes_spec",
        "SCENES_SPEC": "clip_commands_spec",
    }
    # The app writes down what runs while it does, for which its compiler flags want the `%c`.
    environment["LLVM_PROFILE_FILE"] = str(profile.with_name("one%c.profraw"))
    done = subprocess.run(
        [program],
        cwd=ROOT,
        env=environment,
        capture_output=True,
        text=True,
        errors="replace",
        check=False,
    )
    need(
        done.returncode == 0,
        f"the scenario failed:\n{done.stdout[-4000:]}{done.stderr[-4000:]}",
    )
    tools = ROOT / ".robin/tc/host/root/bin"
    data = profile.with_name("one.profdata")
    subprocess.run([tools / "llvm-profdata", "merge", "-o", data, profile], check=True)
    report = [
        tools / "llvm-cov",
        "export",
        "-summary-only",
        "-instr-profile",
        data,
        program,
    ]
    said = subprocess.run(
        report, cwd=ROOT, capture_output=True, check=True, text=True
    ).stdout
    files = json.loads(said)["data"][0]["files"]
    reached = [
        file
        for file in files
        if "src/deluge/" in file["filename"] and file["summary"]["lines"]["covered"]
    ]
    need(len(reached) > 100, f"it reached only {len(reached)} of the app's files")
    print(f"it measures: one scenario reached {len(reached)} of the app's files")


def main():
    parser = common.arguments(__doc__)
    parser.add_argument("gates", nargs="*")
    parser.add_argument("--build", choices=BUILDS, default="host-app")
    parser.add_argument(
        "--cmake", type=Path, help="CMake's build, which need only be configured"
    )
    parser.add_argument(
        "--no-cmake", action="store_true", help="do not compare the flags"
    )
    parser.set_defaults(jobs=os.cpu_count() // 2 or 1)
    options = parser.parse_args()
    build = options.build
    product, cmake_folder, headings = BUILDS[build]
    robin = common.Robin(options)
    robin.build(f"{build}:host_app")
    print(f"{build} builds")
    if not options.no_cmake:
        cmake = (options.cmake or ROOT / cmake_folder).resolve()
        common.configured(cmake)
        targets = common.queried(robin, build, ["host_app"])
        common.compare_flags(
            common.commands_of(targets), common.cmake_commands(cmake), headings
        )
        common.compare_generated(cmake, targets)
    if product:
        place_objects(build)
        program = link(build, product)
        print("golden_vt_render links")
        if build == "host-app-cov":
            measure(program)
        else:
            run_gates(
                product,
                options.gates,
                options.jobs,
                options.scratch.resolve() / f"{build}-gates.log",
            )
    print("all checks passed")


if __name__ == "__main__":
    main()
