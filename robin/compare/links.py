"""Links images of the firmware and reads what is in them, for check_firmware.py."""

import collections
import json
import os
import re
import subprocess
import sys

from common import ROOT, need
from images import Image, memory, plain

sys.path.insert(0, str(ROOT / "robin"))
import image as linking

# Links twice, the second time with the references kept, for images.py. With one thread but for ThinLTO, since the lld of
# toolchain v30, 23.1.0, otherwise corrupts its memory in some links of the firmware, and aborts or keeps code that
# nothing uses.
LINKER = """#!/bin/sh
set -- "$@" -Wl,--threads=1 -Wl,--thinlto-jobs="$DELUGE_LINK_JOBS"
'{clang}' "$@" || exit
test -z "$DELUGE_WITH_REFERENCES" || exec '{clang}' "$@" -Wl,--emit-relocs -o "$DELUGE_WITH_REFERENCES"
"""


class CMake:
    """A build of the firmware by CMake in the folder `build`."""

    def __init__(self, build):
        self.build = build
        home = linking.dbt.toolchain_dir(ROOT)
        folders = [
            home / "python/bin",
            home / "cmake/bin",
            home / "ninja-build",
            home / "ninja-build/bin",
        ]
        self.environment = {
            **os.environ,
            "DELUGE_FW_ROOT": str(ROOT),
            "DBT_TOOLCHAIN_PATH": str(home.resolve().parents[2]),
            "DBT_TOOLCHAIN_ROOT": str(home),
            "PATH": os.pathsep.join([*map(str, folders), os.environ["PATH"]]),
        }
        self.set = {}

    def configure(self, settings=None):
        """Configures it with these values of its options, and all others as they were at first."""
        settings = settings or {}
        again = [f"-U{name}" for name in self.set if name not in settings]
        new = [f"-D{name}={value}" for name, value in settings.items()]
        toolchain = ROOT / "scripts/cmake/CMakeToolchainDelugeClang.cmake"
        always = [
            "-DCMAKE_EXPORT_COMPILE_COMMANDS=TRUE",
            f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        ]
        self.run(
            [
                "cmake",
                "-S",
                ROOT,
                "-B",
                self.build,
                "-G",
                "Ninja Multi-Config",
                *always,
                *again,
                *new,
            ]
        )
        self.set = settings

    def compile(self, configuration, jobs):
        """Compiles what the firmware is linked from."""
        targets = (self.build / "link_closure/app/targets.txt").read_text().split()
        self.run(
            [
                "cmake",
                "--build",
                self.build,
                "--config",
                configuration,
                "-j",
                jobs,
                "--target",
                *targets,
            ]
        )

    def run(self, command):
        done = subprocess.run(
            command,
            cwd=ROOT,
            env=self.environment,
            capture_output=True,
            text=True,
            errors="replace",
            check=False,
        )
        need(
            done.returncode == 0,
            f"{' '.join(map(str, command))}:\n{(done.stdout + done.stderr)[-8000:]}",
        )


def short(library):
    """What a library is called in both builds."""
    library = re.sub(r"_module$|_cc$", "", library)
    if library.endswith("l10n"):  # there are two, one below src/ui
        return library
    return re.sub(r"^(deluge_)?(base_|ui_|storage_)?", "", library)


def listed_archives(build, configuration, firmware, folder):
    """{the library's `short` name: archive} of what CMake's build links into the firmware, in its order.

    Archives the app's objects in `folder`, as device.rs does: those of sdram_sources.txt by themselves."""
    objects = build / f"src/deluge/CMakeFiles/deluge_app.dir/{configuration}"
    entries = [
        line.strip()
        for line in (ROOT / "src/deluge/sdram_sources.txt").read_text().splitlines()
    ]
    entries = [entry for entry in entries if entry and not entry.startswith("#")]

    def in_sdram(path):
        source = path.relative_to(objects).with_suffix("").as_posix()
        return any(
            source.startswith(entry) if entry.endswith("/") else source == entry
            for entry in entries
        )

    # Ninja leaves the objects of sources that are gone.
    outputs = [
        build / entry["output"]
        for entry in json.loads((build / "compile_commands.json").read_text())
    ]
    live = {path for path in outputs if path.is_relative_to(objects)}
    found = {}
    folder.mkdir(parents=True, exist_ok=True)
    for name, wanted in (("deluge_app", False), ("deluge_app_gui", True)):
        archive = found[short(name)] = folder / f"lib{name}.a"
        archive.unlink(missing_ok=True)
        members = [
            path
            for path in sorted(live, key=lambda p: p.parts)
            if in_sdram(path) == wanted
        ]
        need(members, f"there are no objects in {objects}")
        subprocess.run([firmware.archiver(), "crs", archive, *members], check=True)
    for line in (build / f"link_closure/app/{configuration}.txt").read_text().split():
        found[
            short(
                os.path.basename(line)
                .removeprefix("lib")
                .removesuffix(".a")
                .replace("-", "_")
            )
        ] = line
    return found


class Firmware:
    """Links images, as robin/image.py does. It keeps a few files of its own in the folder `work`."""

    def __init__(self, work):
        work.mkdir(parents=True, exist_ok=True)
        self.llvm = linking.LLVM
        self.linker = work / "linker.sh"
        self.linker.write_text(LINKER.format(clang=self.compiler()))
        self.linker.chmod(0o755)

    def tool(self, name):
        return self.llvm / name

    def compiler(self):
        """The one that links the images, and has to have compiled what they are made of."""
        return linking.dbt.llvm_root.llvm_tool("clang++", self.llvm)

    def archiver(self):
        return linking.dbt.llvm_root.llvm_tool("llvm-ar", self.llvm)

    def link(self, listed, folder, jobs, references=None):
        """Links the image of the link list `listed` in Cargo's folder of outputs `folder`. Returns where it is.

        If `references` names a file, that is the same image with the references in it."""
        floor = json.loads(listed.read_text())["options"]["log_floor"]
        settings = {
            "DELUGE_DEVICE_LINK_LIST": str(listed),
            "CARGO_TARGET_ARMV7A_DELUGE_EABIHF_LINKER": str(self.linker),
            "DELUGE_LINK_JOBS": str(jobs),
            "DELUGE_WITH_REFERENCES": str(references or ""),
        }
        made = linking.link(settings, floor, folder, jobs)
        if references:
            need(references.exists(), f"with {listed}, nothing was linked again")
            need(
                self.loaded(references) == self.loaded(made),
                f"{references} is not like {made}",
            )
        return made

    @staticmethod
    def loaded(path):
        """What the device gets, without the hash of it all, and without two sections that lld then swaps."""
        image = Image(path.read_bytes())
        return [
            (
                image.names[i],
                image.sections[i][3],
                image.bytes_at(image.sections[i][3], image.sections[i][5], i),
            )
            for i in image.loaded()
            if image.names[i]
            not in (".note.gnu.build-id", ".eh_frame", ".eh_frame_hdr")
        ]

    def sections(self, image):
        """{name: (address, size)} of the sections that the device loads or clears."""
        said = subprocess.run(
            [self.tool("llvm-readelf"), "-S", "-W", image],
            capture_output=True,
            text=True,
            check=True,
        ).stdout
        found = {}
        for line in said.splitlines():
            row = re.match(
                r"\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+(\w+)\s+\w+\s+(\w+)\s+\w+\s+(\w*)", line
            )
            if row and "A" in row[4]:
                found[row[1]] = (int(row[2], 16), int(row[3], 16))
        return found

    def symbols(self, image):
        """How often there is each (name, size, kind, memory)."""
        command = [self.tool("llvm-nm"), "-S", image]
        found = collections.Counter()
        for line in subprocess.run(
            command, capture_output=True, text=True, check=True
        ).stdout.splitlines():
            fields = line.split()
            if len(fields) == 4:
                kind = fields[2].lower()
                found[
                    plain(fields[3]),
                    int(fields[1], 16),
                    kind,
                    memory(int(fields[0], 16)),
                ] += 1
        return found
