"""Tests of the OpenOCD config's straight-to-RAM load (scripts/debug/openocd/rza1l.cfg): it refuses an ELF with
SDRAM content and takes an SRAM-only one. OpenOCD runs the config with the dummy adapter, so no probe is touched;
they use the first `openocd` on PATH that has the dummy adapter (vendor builds, such as Quartus's, leave it out;
`./dbt` appends its toolchain's) and skip when there is none."""

import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

CFG = Path(__file__).resolve().parents[1] / "debug" / "openocd" / "rza1l.cfg"
GDBINIT = Path(__file__).resolve().parents[1] / "debug" / "gdbinit"


def has_dummy_adapter(openocd: str) -> bool:
    """Whether @p openocd can run a config with the dummy adapter."""
    try:
        probe = subprocess.run(
            [openocd, "-c", "adapter driver dummy", "-c", "shutdown"],
            capture_output=True,
            text=True,
            timeout=30,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired):
        return False
    return probe.returncode == 0


def dummy_capable_openocd() -> str | None:
    """The first `openocd` on PATH that has the dummy adapter."""
    for directory in os.environ.get("PATH", "").split(os.pathsep):
        openocd = shutil.which("openocd", path=directory)
        if openocd is not None and has_dummy_adapter(openocd):
            return openocd
    return None


OPENOCD = dummy_capable_openocd()


def build_elf(loads) -> bytes:
    """A little-endian ELF32 with only program headers: @p loads ((type, paddr, filesz, memsz))."""
    header = bytearray(52)
    header[:4] = b"\x7fELF"
    header[4] = 1  # ELFCLASS32
    header[5] = 1  # ELFDATA2LSB
    struct.pack_into("<HHI", header, 0x10, 2, 40, 1)  # ET_EXEC, EM_ARM
    struct.pack_into(
        "<III", header, 0x18, 0x20020000, 52, 0
    )  # e_entry, e_phoff, e_shoff
    struct.pack_into("<HHHHHH", header, 0x28, 52, 32, len(loads), 40, 0, 0)
    phdrs = b"".join(
        struct.pack("<IIIIIIII", ptype, 0, paddr, paddr, filesz, memsz, 6, 4)
        for ptype, paddr, filesz, memsz in loads
    )
    return bytes(header) + phdrs


SRAM_ONLY = [
    (1, 0x20020000, 0x9CB4, 0x9CB4),
    (1, 0x2002C000, 0, 0x2D4000),
    (1, 0x602B0000, 0, 0x4040),
]
SDRAM_BSS_ONLY = SRAM_ONLY + [(1, 0x0C000000, 0, 0x208E0F)]
SEGMENTED = SDRAM_BSS_ONLY + [
    (1, 0x0C208E10, 0xF9AE8, 0xF9AE8),
    (0x70000001, 0x0C3028F8, 0x14370, 0x14370),
]
SDRAM_MIRROR = SRAM_ONLY + [(1, 0x4C000000, 0x100, 0x100)]


@unittest.skipIf(OPENOCD is None, "no openocd with the dummy adapter on PATH")
class DelugeLoadTest(unittest.TestCase):
    def openocd(self, loads, command: str) -> str:
        """Runs @p command (with ELF standing for the ELF built from @p loads) after the config, and returns the
        output."""
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "image.elf"
            elf.write_bytes(build_elf(loads))
            out = subprocess.run(
                [
                    OPENOCD,
                    "-c",
                    "adapter driver dummy",
                    "-f",
                    str(CFG),
                    "-c",
                    command.replace("ELF", elf.as_posix()),
                    "-c",
                    "shutdown",
                ],
                capture_output=True,
                text=True,
                timeout=30,
                check=False,
            )
        return out.stdout + out.stderr

    def sdram_loads(self, loads) -> str:
        out = self.openocd(loads, 'echo "loads=<[deluge_elf_sdram_loads ELF]>"')
        self.assertIn("loads=<", out)
        return out.split("loads=<", 1)[1].split(">", 1)[0]

    def test_an_sram_only_elf_has_no_sdram_content(self):
        self.assertEqual(self.sdram_loads(SRAM_ONLY), "")

    def test_sdram_bss_alone_writes_nothing_to_sdram(self):
        self.assertEqual(self.sdram_loads(SDRAM_BSS_ONLY), "")

    def test_a_segmented_elf_names_its_sdram_loads(self):
        self.assertEqual(self.sdram_loads(SEGMENTED), "0x0C208E10")

    def test_the_uncached_sdram_mirror_counts(self):
        self.assertEqual(self.sdram_loads(SDRAM_MIRROR), "0x4C000000")

    def test_the_load_refuses_a_segmented_elf_before_it_touches_the_core(self):
        out = self.openocd(SEGMENTED, "deluge_load ELF 0x20020000")
        self.assertIn("has SDRAM content (PT_LOAD at 0x0C208E10)", out)
        self.assertIn("tools/deluge_jlink.py", out)
        # The refusal comes first: the halt (deluge_prepare) never runs.
        self.assertNotIn("arp_halt", out)

    def test_the_load_takes_an_sram_only_elf_to_the_core(self):
        out = self.openocd(SRAM_ONLY, "deluge_load ELF 0x20020000")
        self.assertNotIn("SDRAM content", out)
        # Past the check, the halt is attempted (and fails: the dummy adapter has no target).
        self.assertIn("deluge_halt_reset", out)


class GdbinitTest(unittest.TestCase):
    def test_deluge_load_has_no_unchecked_gdb_load(self):
        """GDB has no Python here to read the ELF, so every load goes through the config's checked deluge_load."""
        body = (
            GDBINIT.read_text().split("define deluge-load", 1)[1].split("\nend\n", 1)[0]
        )
        self.assertNotRegex(body, r"(?m)^\s*load\b")
        self.assertIn("monitor deluge_load", body)


if __name__ == "__main__":
    unittest.main()
