#! /usr/bin/env python3
"""The device image's linker: links until the SDRAM content's pack reserve is the pack's own size.

cargo runs this in place of clang++ (task-build.py's device_cxx_env). The image carries its SDRAM content deflated in
`.sdram_init_pack` (src/platform/device/linker/sdram_sections.x), sized by `__sdram_init_pack_size`, which the linker
cannot know: the content is the link's own output. So the link runs with a trial reserve, the content it placed is
deflated (sdram_pack.py), and while the reserve is not exactly the deflated size the link runs again with that size.

The reserve is the fixed point: one that the content of its own link packs into exactly. The content does not depend
on the reserve (nothing in it refers to an address past the pack), so one relink reaches it; were that to change, a
second relink is allowed, and a size that still does not settle fails the link. No slack is added: the reserve is the size
measured on the ELF handed back, and the staging's pack (sdram_pack.pack_elf), which deflates with the same zlib,
fails the build when the content does not fit, so a byte past the pack would be image room spent on nothing.

The trial is the last link's reserve, kept in the LTO cache directory, so an edit that leaves the SDRAM content's
packed size alone (any SRAM-side or Rust change) links once. Without one, or when its link fails (the content grew
and the image overruns the RTT reserve), the trial is the pack's header alone. Only the fixed point is accepted, so
the image does not depend on the trial.

A relink redoes the Rust half's LTO codegen: rustc's `lto = true` hands lld one full-LTO module, which lld does not
cache. The C++ half is ThinLTO, and its modules come from the cache the links share.
"""

import os
import subprocess
import sys
from collections.abc import Callable, Sequence
from pathlib import Path

import sdram_pack

# The real linker driver (clang++), the objcopy that reads the content, the Python whose zlib the staging packs with
# (another zlib build emits a stream of a different size for the same content), and the ThinLTO cache directory.
LINKER_ENV = "DELUGE_DEVICE_LINKER"
OBJCOPY_ENV = "DELUGE_DEVICE_OBJCOPY"
PYTHON_ENV = "DELUGE_DEVICE_PYTHON"
LTO_CACHE_ENV = "DELUGE_DEVICE_LTO_CACHE"

RESERVE_SYMBOL = "__sdram_init_pack_size"
# The last link's reserve, in the LTO cache directory: the next link's trial.
LAST_RESERVE_FILE = "sdram_pack_reserve"

# Relinks after the trial's link. One reaches the fixed point while the content does not depend on the reserve; the
# second allows for content that does. Past that the size does not settle.
MAX_RELINKS = 2


# The cache's bound: a link adds about 150 MB of C++ modules, and lld drops the least recently used past this.
CACHE_POLICY = "cache_size_bytes=1g"


def link(
    linker: str, args: Sequence[str], cache: Path, reserve: int, quiet: bool
) -> int:
    """Links with `reserve` bytes for the pack; `quiet` drops the output, for a trial whose failure is retried."""
    return subprocess.run(
        [
            linker,
            *args,
            f"-Wl,--thinlto-cache-dir={cache}",
            f"-Wl,--thinlto-cache-policy={CACHE_POLICY}",
            f"-Wl,--defsym={RESERVE_SYMBOL}={reserve}",
        ],
        check=False,
        capture_output=quiet,
    ).returncode


def settle(
    link: Callable[[int, bool], int], packed_size: Callable[[], int], cache: Path
) -> int:
    """Links (`link(reserve, quiet)`) until the linked content's `packed_size()` is the reserve it was linked with.

    Returns the exit status: the failing link's, or 1 when the size does not settle.
    """
    last = cache / LAST_RESERVE_FILE
    try:
        reserve = int(last.read_text())
    except (OSError, ValueError):
        reserve = None
    if reserve is None or link(reserve, True) != 0:
        reserve = sdram_pack.HEADER.size
        if (result := link(reserve, False)) != 0:
            return result
    for relinks in range(MAX_RELINKS + 1):
        needed = packed_size()
        if needed == reserve:
            last.write_text(str(reserve))
            return 0
        if relinks == MAX_RELINKS:
            break
        reserve = needed
        if (result := link(reserve, False)) != 0:
            return result
    print(
        f"device_link: the SDRAM content's pack did not settle in {MAX_RELINKS} relinks: the last reserved "
        f"{reserve} B and its content packs to {needed} B",
        file=sys.stderr,
    )
    return 1


def main(args: Sequence[str]) -> int:
    python = os.environ.get(PYTHON_ENV)
    if python and Path(python).resolve() != Path(sys.executable).resolve():
        os.execv(python, [python, __file__, *args])
    linker = os.environ[LINKER_ENV]
    objcopy = Path(os.environ[OBJCOPY_ENV])
    cache = Path(os.environ[LTO_CACHE_ENV])
    cache.mkdir(parents=True, exist_ok=True)
    elf = Path(args[list(args).index("-o") + 1])
    return settle(
        lambda reserve, quiet: link(linker, args, cache, reserve, quiet),
        lambda: sdram_pack.packed_size(elf, objcopy),
        cache,
    )


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
