#! /usr/bin/env python3
import argparse
import subprocess
import sys
import time
from pathlib import Path

import util

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))

import deluge_events
import sysex_events


def argparser():
    parser = argparse.ArgumentParser(
        prog="sysex-logging",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description="Read the device's event stream over the MIDI debug cable, decoded by deluge-events",
        epilog="""\nusage example: dbt sysex-logging --elf build/Debug/deluge.elf 123
                  read the events on MIDI port # 123, against the ELF the device runs""",
        exit_on_error=False,
    )
    parser.group = "Development"
    parser.add_argument(
        "ports",
        nargs="*",
        help="""MIDI output and input port numbers. Example: 123 312. If only one port
                number is given, same number is used for both. If no port numbers are
                given, first output and input ports whose names start with "Deluge",
                if any, are automatically used. Use 'dbt sysex-logging -h' to list
                available ports""",
        type=int,
    )
    parser.add_argument(
        "--elf",
        type=Path,
        help="the ELF the device runs; without it, deluge-events finds it by build id in --elf-dir",
    )
    parser.add_argument(
        "--elf-dir",
        type=Path,
        action="append",
        default=[],
        help="a directory deluge-events searches for the ELF by build id (repeatable)",
    )
    parser.add_argument(
        "--level",
        action="append",
        default=[],
        metavar="NAME=LEVEL",
        help="set a log channel's runtime level first (repeatable; levels "
        + ", ".join(deluge_events.LEVELS)
        + ")",
    )
    return parser


def parse_level(text):
    name, _, level = text.partition("=")
    return sysex_events.level_message(name, level)


def sysex_console(midiout, midiin, decoder_args, levels):
    """Turns the drain on, sets the levels, and feeds each message's frames to deluge-events until Ctrl-C."""
    midiin.ignore_types(False, True, True)
    decoder = subprocess.Popen(
        [str(deluge_events.binary()), *decoder_args, "-"], stdin=subprocess.PIPE
    )
    midiout.send_message(sysex_events.enable_message(True))
    for message in levels:
        midiout.send_message(message)
    try:
        while decoder.poll() is None:
            msg_and_dt = midiin.get_message()
            if not msg_and_dt:
                # A short sleep, so the loop does not spin on an idle port.
                time.sleep(0.01)
                continue
            frames = sysex_events.frames_of(msg_and_dt[0])
            if frames:
                decoder.stdin.write(frames)
                decoder.stdin.flush()
    except KeyboardInterrupt:
        pass
    finally:
        midiout.send_message(sysex_events.enable_message(False))
        decoder.stdin.close()
        decoder.wait()


def main():
    try:
        import rtmidi
    except ImportError:
        util.install_rtmidi()
    finally:
        import rtmidi

    midiout = rtmidi.MidiOut()
    midiin = rtmidi.MidiIn()

    parser = argparser()
    ok = False
    try:
        args = parser.parse_args()
        outport, inport, *_ = args.ports + [None, None]

        if outport and not inport:
            inport = outport

        outport = util.ensure_midi_port(
            "output", midiout, outport, prefer="Deluge SysEx"
        )
        inport = util.ensure_midi_port("input ", midiin, inport, prefer="Deluge SysEx")

        levels = [parse_level(text) for text in args.level]
        midiout.open_port(outport)
        midiin.open_port(inport)
        ok = True
    except Exception as e:  # noqa: BLE001 - report any setup failure, then exit in finally
        util.note(f"ERROR: {e}")
    finally:
        if not ok:
            util.report_available_midi_ports("output", midiout)
            util.report_available_midi_ports("input", midiin)
            sys.exit(1)

    decoder_args = [*(["--elf", str(args.elf)] if args.elf else [])]
    for d in args.elf_dir:
        decoder_args += ["--elf-dir", str(d)]
    with midiout:
        sysex_console(midiout, midiin, decoder_args, levels)


if __name__ == "__main__":
    main()
