#! /usr/bin/env python3
"""`dbt debug-view`: build the firmware and open deluge-sdk's debug view on it (`cargo deluge view`, from the SDK
checkout the build's crates come from), J-Link to the rig unless told otherwise."""

import argparse
import importlib
import os
import signal
import subprocess
import sys
from pathlib import Path

import debug_view
import rig_lock  # in tools/, which debug_view puts on the path
import sdk_tools
import util

task_build = importlib.import_module("task-build")
task_run = importlib.import_module("task-run")


def argparser():
    parser = argparse.ArgumentParser(
        prog="debug-view",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description="Build the firmware and open the debug view on it: its log, spans, counters and faults, live",
        epilog="""\nusage example: dbt debug-view
                  Build build/RelWithDebInfo/deluge.elf, load it on the rig ($DELUGE_PROBE_HOST) over J-Link, and
                  open the view in the browser. Park the rig afterwards: tools/rig.py park.
                  Anything after -- goes to `cargo deluge view` (--no-open, --http-port N, --host ADDR).""",
    )
    parser.group = "Development"
    parser.add_argument(
        "config",
        nargs="?",
        default="relwithdebinfo",
        choices=list(task_build.BUILD_CONFIGS)
        + list(task_build.BUILD_CONFIGS.values()),
        help="Configuration to build (default: relwithdebinfo, the device dev build; release has no log sites).",
    )
    parser.add_argument(
        "-f",
        "--file",
        help="View this prebuilt ELF instead of building (config is ignored).",
    )
    source = parser.add_mutually_exclusive_group()
    source.add_argument(
        "--usb",
        action="store_true",
        help="Upload over USB (dev mode) and stream from the sysex cable.",
    )
    source.add_argument(
        "--jlink",
        metavar="SELECT",
        help="The J-Link probe (USB, USB=<serial>, IP=<host>); default the rig's, IP=<$DELUGE_PROBE_HOST>.",
    )
    parser.add_argument(
        "--no-upload",
        action="store_true",
        help="Attach to the image that runs, upload nothing, and build nothing: the ELF is --file's, else the one built"
        " last for the configuration, which must be the running image's.",
    )
    parser.add_argument(
        "--capture-dir",
        default="build/view-captures",
        help="Where the view records the stream (default: build/view-captures).",
    )
    rig_lock.add_argument(parser)
    return parser


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else list(argv)
    split = argv.index("--") if "--" in argv else len(argv)
    args = argparser().parse_args(argv[:split])
    extra = argv[split + 1 :]

    root = util.get_git_root()
    os.chdir(root)
    try:
        source = debug_view.source_args(
            args.usb, args.jlink, os.environ.get("DELUGE_PROBE_HOST")
        )
        debug_view.check_extra(extra)
    except ValueError as e:
        util.note(f"ERROR: {e}")
        return 2

    if args.file:
        elf = Path(args.file)
        if not elf.is_file():
            util.note(f"ERROR: {elf} does not exist.")
            return 1
    else:
        if debug_view.builds(args.file, args.no_upload):
            result = task_build.main([args.config])
            if result != 0:
                return result
        try:
            elf = Path(task_run.find_elf(args.config))
        except RuntimeError as e:
            util.note(f"ERROR: {e}")
            return 1

    try:
        sdk, host = sdk_tools.find_sdk(root, task_build.sdk_config_args(root))
    except sdk_tools.SdkToolError as e:
        util.note(f"ERROR: cannot find deluge-sdk's view: {e}")
        return 1
    view = debug_view.view_args(
        source, elf.resolve(), args.no_upload, Path(args.capture_dir).resolve(), extra
    )
    # Its own target directory: the uf2 staging builds the same tool without its default features. Built before the
    # rig is held, so a first build or a compile error keeps no one else off it.
    target = root / "target" / "cargo-deluge-view"
    built = subprocess.run(
        sdk_tools.cargo_deluge_build_command(sdk, target, host, None), check=False
    )
    if built.returncode != 0:
        util.note("ERROR: deluge-sdk's view did not build")
        return built.returncode
    cmd = [str(sdk_tools.cargo_deluge_binary(target, host)), "deluge", *view]

    def run() -> int:
        # Ctrl-C is the view's to act on (it stops; a capture's torn last chunk is dropped when read): this process
        # waits for it to end, then lets the rig go. A handler, not SIG_IGN, which the view would inherit.
        previous = signal.signal(signal.SIGINT, lambda *_: None)
        try:
            return debug_view.exit_code(subprocess.run(cmd, check=False).returncode)
        finally:
            signal.signal(signal.SIGINT, previous)

    return rig_lock.guarded(
        debug_view.rig_host(source), "dbt debug-view", args.wait, run
    )


if __name__ == "__main__":
    sys.exit(main())
