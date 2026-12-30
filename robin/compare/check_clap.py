"""Builds the CLAP plugins with Robin, compares their flags with CMake's, and loads them.

Usage: check_clap.py [--cmake <build folder>] [--robin <program>] [--jobs <number>]
"""

import ctypes
from pathlib import Path

import common
from common import ROOT, need

PLUGINS = ["deluge-modern", "deluge-fx"]
# Libraries that CMake compiles and no plugin links.
UNUSED = ["deluge_dsp_fp_fma"]


class Entry(ctypes.Structure):
    """`clap_plugin_entry` of CLAP's entry.h."""

    _fields_ = [
        ("version", ctypes.c_uint32 * 3),
        ("init", ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_char_p)),
        ("deinit", ctypes.CFUNCTYPE(None)),
        ("get_factory", ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_char_p)),
    ]


class Factory(ctypes.Structure):
    """The start of `clap_plugin_factory` of CLAP's plugin-factory.h."""

    _fields_ = [("count", ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p))]


def plugins_in(path):
    """How many plugins the file offers, once it is loaded as a host does it."""
    entry = Entry.in_dll(ctypes.CDLL(str(path)), "clap_entry")
    need(
        entry.version[0] == 1 and entry.init(str(path).encode()),
        f"{path.name} does not start",
    )
    factory = entry.get_factory(b"clap.plugin-factory")
    need(factory, f"{path.name} has no factory")
    count = ctypes.cast(factory, ctypes.POINTER(Factory)).contents.count(factory)
    entry.deinit()
    return count


def main():
    parser = common.arguments(__doc__)
    parser.add_argument(
        "--cmake",
        type=Path,
        help="compare the flags with this build, which need only be configured",
    )
    options = parser.parse_args()
    robin = common.Robin(options)
    robin.build(*(f"clap:{name}" for name in PLUGINS))
    if options.cmake:
        build = options.cmake.resolve()
        common.configured(build)
        targets = common.queried(robin, "clap", PLUGINS)
        ours, theirs = (
            common.commands_of(targets),
            common.without_batches(common.cmake_commands(build, UNUSED)),
        )
        # CMake's has more libraries than the plugins need.
        need(
            ours.keys() <= theirs.keys(),
            f"only Robin compiles {sorted(ours.keys() - theirs.keys())}",
        )
        common.compare_flags(
            ours, {source: theirs[source] for source in ours}, ["For the plugins"]
        )
        common.compare_generated(build, targets)
    for name in PLUGINS:
        count = plugins_in(ROOT / ".robin/out/clap" / f"{name}.clap")
        need(count > 0, f"{name}.clap offers no plugins")
        print(f"{name}.clap loads and offers {count}")
    print("all checks passed")


if __name__ == "__main__":
    main()
