"""Links golden_vt_render, the simulator, with the app that Robin has compiled for a computer.

Usage: robin/simulator.py <link list> <folder>

It is the command of the product `simulator` in robin.toml, which `robin build host-app:simulator` runs with the list
host_app.link.json and a folder for the program.
"""

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts/tasks"))
import test_builds


def link(listed, product, folder=ROOT / test_builds.SHARED_TARGET_SUBDIR):
    """Builds the simulator `product` as test_builds.py does, but with the libraries that the link list `listed` names.
    Cargo's outputs go to `folder`, unless the product has one of its own."""
    environment = {
        **os.environ,
        "CARGO_TARGET_DIR": str(folder),
        "DELUGE_HOSTAPP_LINK_LIST": str(listed),
    }
    for step in test_builds.products(ROOT)[product].steps(ROOT):
        done = subprocess.run(
            step.argv, cwd=step.cwd, env=environment | step.env, check=False
        )
        if done.returncode:
            sys.exit(f"{step.what} failed: {' '.join(step.argv)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("list", type=Path)
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    # Not the folder of `./dbt test`, which may be running the simulator that CMake's build has there.
    folder = ROOT / "build/cargo-robin/host-app"
    link(args.list, "golden-vt-render", folder)
    name = "golden_vt_render"
    shutil.copy2(folder / test_builds.HARNESS_PROFILE / name, args.folder / name)


if __name__ == "__main__":
    main()
