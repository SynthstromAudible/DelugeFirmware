#! /usr/bin/env python3
import argparse
import importlib
import os
import subprocess
from collections.abc import Sequence

import util

BUILD_DIR = "build"
TOOLCHAIN_FILE = "scripts/cmake/CMakeToolchainDelugeClang.cmake"


class CondensedChoiceFormatter(argparse.ArgumentDefaultsHelpFormatter):
    def _format_action_invocation(self, action):
        if not action.option_strings or action.nargs == 0:
            return super()._format_action_invocation(action)
        default = self._get_default_metavar_for_optional(action)
        args_string = self._format_args(action, default)
        return ", ".join(action.option_strings) + " " + args_string


def argparser() -> argparse.ArgumentParser:
    def fmt(prog):
        return CondensedChoiceFormatter(prog)

    parser = argparse.ArgumentParser(
        prog="configure",
        description="Configure a CMake build (automatically called by build)",
        formatter_class=fmt,
    )
    parser.add_argument(
        "-f", "--force", help="Forcibly (re)configure the project.", action="store_true"
    )
    parser.add_argument(
        "-m",
        "--tag-metadata",
        help="Tag any builds with this configuration with a metadata suffix",
        action="store_true",
    )
    parser.add_argument(
        "-t",
        "--type",
        help="The type of metadata tag (only applicable with -m)",
        default="dev",
        choices=["dev", "nightly", "alpha", "beta", "rc", "release"],
    )
    parser.add_argument(
        "--runtimes",
        help="The device's C and C++ runtimes: gnu (GCC's newlib and libstdc++) or llvm (picolibc and libc++). "
        "Kept in the tree's cache; a reconfigure without it keeps the tree's setting.",
        choices=["gnu", "llvm"],
    )
    parser.group = "Building"
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    (args, unknown_args) = argparser().parse_known_args(argv)

    project_root = util.get_git_root()
    build_dir = project_root.absolute() / BUILD_DIR
    source_dir = project_root.absolute()

    if args.force:
        result = importlib.import_module("task-nuke").main()
        if result != 0:
            return result

    configure_args = []
    configure_args += ["-B", build_dir]  # build location
    configure_args += ["-S", source_dir]  # project root
    configure_args += ["-G", "Ninja Multi-Config"]  # generator

    configure_args += [
        # No CMAKE_CROSS_CONFIGS: with any cross-config set, CMake's per-config ninja files repeat each C++ module's
        # module-map outputs once per configuration, which ninja rejects. Without it a bare `ninja` builds Debug only.
        "-DCMAKE_EXPORT_COMPILE_COMMANDS:BOOL=TRUE",  # export compile commands
        f"-DCMAKE_TOOLCHAIN_FILE={project_root.absolute() / TOOLCHAIN_FILE}",
    ]

    if args.runtimes:
        configure_args += [f"-DDELUGE_RUNTIMES:STRING={args.runtimes}"]

    # Append unknown arguments to CMake arglist
    configure_args += unknown_args

    # add the metadata suffix (see project CMakeLists.txt)
    if args.tag_metadata:
        configure_args += [
            "-DENABLE_VERSIONED_OUTPUT:BOOL=TRUE",
            f"-DRELEASE_TYPE:STRING={args.type.lower()}",
        ]

    result = subprocess.run(["cmake"] + configure_args, env=os.environ, check=False)
    return result.returncode


if __name__ == "__main__":
    main()
