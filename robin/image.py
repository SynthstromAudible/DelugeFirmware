"""Links the firmware that Robin has compiled, checks the image as `dbt build` does, and writes its .hex and .uf2.

Usage: robin/image.py <link list> <folder> <jobs>

It is the command of the product `image` in robin.toml, which `robin build firmware:image` runs with the list
app.link.json and a folder for the three files. DELUGE_CARGO_ARGS has more arguments for `cargo build`, written as for a
shell.
"""

import argparse
import importlib
import json
import os
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
# Panic messages name the source they are in, and `dbt` takes this folder off the names, but only where the variable says
# which it is. `./dbt` sets it to the toolchain's; without it, Cargo uses this one.
os.environ.setdefault("CARGO_HOME", str(Path.home() / ".cargo"))
sys.path.insert(0, str(ROOT / "scripts/tasks"))
dbt = importlib.import_module("task-build")


def toolchain_or_exit():
    """Ends the script unless the toolchain is there, in the version that this checkout needs."""
    folder = dbt.toolchain_dir(ROOT)
    wanted = (ROOT / "toolchain/REQUIRED_VERSION").read_text().strip()
    how = "./dbt downloads it on its first run; DBT_TOOLCHAIN_PATH names another checkout to take it from"
    if not folder.is_dir():
        sys.exit(f"there is no toolchain in {folder}. {how}.")
    version = folder / "VERSION"
    found = version.read_text().strip() if version.is_file() else "unknown"
    if found != wanted:
        sys.exit(
            f"the toolchain in {folder} has version {found}, and this checkout needs {wanted}. {how}."
        )


LLVM = dbt.atfe_bin(ROOT)
OPTIONS = {
    "objdump": "llvm-objdump",
    "nm": "llvm-nm",
    "objcopy": "llvm-objcopy",
    "readelf": "llvm-readelf",
}
OPTIONS["cxxfilt"] = "llvm-cxxfilt"


def link(settings, floor, folder, jobs, more=()):
    """Links an image in Cargo's folder of outputs `folder`. Returns where it is.

    `settings`: the variables that tell device.rs what C++ to take. `floor`: the log floor of that C++.
    """
    environment = {
        **os.environ,
        **dbt.device_cxx_env(ROOT, "Release", "llvm"),
        **dbt.build_identity.identity_env(ROOT, folder),
        "CARGO_TARGET_DIR": str(folder),
        **settings,
    }
    command = [
        "cargo",
        "build",
        "-p",
        dbt.RUST_PACKAGE,
        "--target",
        dbt.RUST_TARGET,
        "-Zbuild-std=core,alloc",
    ]
    command += [
        "-Zjson-target-spec",
        "--release",
        "--jobs",
        str(jobs),
        *dbt.device_feature_args(list(more), "", floor),
    ]
    done = subprocess.run(
        [*command, *more, *dbt.sdk_config_args(ROOT)],
        cwd=ROOT,
        env=environment,
        check=False,
    )
    if done.returncode:
        sys.exit(done.returncode)
    return folder / Path(dbt.RUST_TARGET).stem / "release/deluge-rust"


def check(image, is_bench):
    """What `dbt build` checks after the link. Changes the image: its sections of zeros take no room afterwards."""
    dbt.zero_sections.check(
        image, LLVM / "llvm-readelf", LLVM / "llvm-objcopy", LLVM / "llvm-nm"
    )
    dbt.memory_routines.check(image, LLVM / "llvm-nm")
    dbt.unloaded_sections.check(image)
    command = [sys.executable, "tools/check_placement.py", str(image)]
    command += [f"--{name}={LLVM / tool}" for name, tool in OPTIONS.items()] + [
        "--bench-image"
    ] * is_bench
    subprocess.run(command, cwd=ROOT, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("list", type=Path)
    parser.add_argument("folder", type=Path)
    parser.add_argument("jobs", type=int)
    args = parser.parse_args()
    toolchain_or_exit()
    options = json.loads(args.list.read_text())["options"]
    linked = link(
        {"DELUGE_DEVICE_LINK_LIST": str(args.list)},
        options["log_floor"],
        # One for each of Robin's builds, which may run at once.
        ROOT / "build/cargo-robin" / args.list.parent.name,
        args.jobs,
        shlex.split(os.environ.get("DELUGE_CARGO_ARGS", "")),
    )
    image = args.folder / "deluge.elf"
    shutil.copy2(linked, image)
    try:
        check(image, options["dsp_bench"] == "on")
    except (
        dbt.zero_sections.ZeroSectionError,
        dbt.memory_routines.MemoryRoutineError,
        dbt.unloaded_sections.LoadedRecords,
    ) as error:
        sys.exit(str(error))
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
    subprocess.run(
        [LLVM / "llvm-objcopy", "-O", "ihex", "-S", image, image.with_suffix(".hex")],
        check=True,
    )
    if dbt.stage_uf2.stage(
        ROOT, dbt.sdk_config_args(ROOT), image, image.with_suffix(".uf2")
    ):
        sys.exit("the .uf2 could not be written")


if __name__ == "__main__":
    main()
