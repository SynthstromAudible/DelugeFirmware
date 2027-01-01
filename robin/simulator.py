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


def program(product):
    """Where Cargo puts the simulator `product` of test_builds.py, and the tests look for it."""
    return test_builds.products(ROOT)[product].outputs(ROOT)[0]


def link(listed, product):
    """Builds the simulator `product` as test_builds.py does, but with the libraries that the link list `listed` names.
    Returns where it is."""
    environment = {
        **os.environ,
        "CARGO_TARGET_DIR": str(ROOT / test_builds.SHARED_TARGET_SUBDIR),
        "DELUGE_HOSTAPP_LINK_LIST": str(listed),
    }
    # None may be left that is not of this link.
    program(product).unlink(missing_ok=True)
    for step in test_builds.products(ROOT)[product].steps(ROOT):
        done = subprocess.run(
            step.argv, cwd=step.cwd, env=environment | step.env, check=False
        )
        if done.returncode:
            sys.exit(f"{step.what} failed: {' '.join(step.argv)}")
    return program(product)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("list", type=Path)
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    made = link(args.list, "golden-vt-render")
    shutil.copy2(made, args.folder / made.name)


if __name__ == "__main__":
    main()
