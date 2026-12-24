"""Builds the firmware with Robin, links it with Cargo, and compares it with CMake's.

Usage: check_firmware.py [--parts <name> ...] [--cmake <build folder>] [--robin <program>] [--jobs <number>]

The parts, all of them unless told otherwise:
  flags    every source is compiled with CMake's flags, in each build
  options  the same with the build's options changed
  images   the images have the same sections and symbols as those made of CMake's libraries, and pass dbt's checks
  debug    the debug build, too large to link, has the same code for each source
"""

import concurrent.futures
import json
import re
import shutil
import subprocess
from pathlib import Path

import common
import objects
import tomllib
from common import ROOT, need
from images import Image
from links import CMake, Firmware, linking, listed_archives, short

PARTS = ["flags", "options", "images", "debug"]
# Robin's builds, and CMake's configurations.
BUILDS = {
    "firmware": "Release",
    "firmware-dev": "RelWithDebInfo",
    "firmware-debug": "Debug",
}
# The README's tables of what the flags of each differ in.
OPTIMIZED, DEBUG = (
    "For the optimized firmware",
    "For the firmware's development and debug builds",
)
TABLES = {
    "firmware": [OPTIMIZED],
    "firmware-dev": [OPTIMIZED, DEBUG],
    "firmware-debug": [DEBUG],
}

UBSAN = "For the firmware with checks for undefined behaviour"

# The build's options: Robin's name, CMake's name, and what CMake says for `on` and `off`.
OPTIONS = {
    "audit": "DELUGE_CONTRACT_AUDIT_DEVICE",
    "debug_opt_level": "DELUGE_DEBUG_OPT_LEVEL",
    "device_ubsan": "DELUGE_UBSAN",
    "dsp_bench": "DELUGE_DSP_BENCH",
    "dsp_bench_cases": "DELUGE_DSP_BENCH_CASES",
    "dsp_bench_only": "DELUGE_DSP_BENCH_ONLY",
    "dsp_bench_skip": "DELUGE_DSP_BENCH_SKIP",
    "log_floor": "DELUGE_LOG_FLOOR",
    "matrix_debug": "ENABLE_MATRIX_DEBUG",
    "release_type": "RELEASE_TYPE",
    "runtime_check": "DELUGE_RUNTIME_CHECK",
    "stream_bench": "DELUGE_STREAM_BENCH",
    "stream_bench_song_a": "DELUGE_STREAM_BENCH_SONG_A",
    "stream_bench_song_b": "DELUGE_STREAM_BENCH_SONG_B",
    "ubsan_dirs": "DELUGE_UBSAN_SOURCE_DIRS",
    "voice_budget_percent": "DELUGE_VOICE_BUDGET_PERCENT",
    "wavetable_load_bench": "DELUGE_WAVETABLE_LOAD_BENCH",
    "wfm_chunk": "DELUGE_WFM_CHUNK",
}
# What to try, besides each list of the DSP bench's cases.
CHOICES = [
    {"device_ubsan": "on"},
    {"device_ubsan": "on", "ubsan_dirs": "gui/ui;model/song"},
    {"release_type": "rc", "audit": "on"},
    {"release_type": "release", "matrix_debug": "on"},
    {"release_type": "beta", "voice_budget_percent": "70"},
    {"release_type": "alpha"},
    {"release_type": "nightly"},
    {"stream_bench": "on"},
    {
        "stream_bench": "on",
        "stream_bench_song_a": "SONGS/A.XML",
        "stream_bench_song_b": "SONGS/B C.XML",
    },
    {"wavetable_load_bench": "on", "debug_opt_level": "2"},
    {
        "dsp_bench": "on",
        "runtime_check": "on",
        "dsp_bench_only": "sl_",
        "dsp_bench_skip": "a,b",
        "wfm_chunk": "16",
    },
    *(
        {"log_floor": level}
        for level in ("trace", "debug", "info", "warn", "error", "off")
    ),
]


def cmake_settings(options):
    said = {"on": "ON", "off": "OFF"}
    found = {}
    for name, value in options.items():
        value = value if name == "log_floor" else said.get(value, value)
        found[OPTIONS[name]] = f"-O{value}" if name == "debug_opt_level" else value
    return found


def compare(name, ours, theirs, choice=None, quiet=False):
    """Compares the flags of the build `name`. With `device_ubsan`, more may differ, but only in its folders."""
    choice = choice or {}
    folders = (
        choice.get("ubsan_dirs", "memory;util/container").split(";")
        if "device_ubsan" in choice
        else []
    )
    folders = tuple(f"src/deluge/{folder}/" for folder in folders)
    theirs = common.without_batches(theirs)
    headings = ["For the firmware", *TABLES[name]]
    checked = {
        name
        for name in ours.keys() | theirs.keys()
        if folders and name.startswith(folders)
    }
    need(checked or not folders, f"there are no sources in {folders}")
    for sources, more in (
        ((ours.keys() | theirs.keys()) - checked, []),
        (checked, [UBSAN]),
    ):
        if sources:
            mine, other = (
                {name: flags for name, flags in all_.items() if name in sources}
                for all_ in (ours, theirs)
            )
            common.compare_flags(
                mine, other, headings + more, always="For the device", quiet=quiet
            )


def compare_build(robin, name, cmake, choice=None):
    """Compares the flags and generated files of the build `name`. Returns how many such files there are."""
    chosen = [f"{option}={value}" for option, value in (choice or {}).items()]
    targets = common.queried(robin, name, ["app"], chosen)
    compare(
        name,
        common.commands_of(targets),
        cmake_commands(cmake, BUILDS[name]),
        choice,
        quiet=choice is not None,
    )
    return common.compare_generated(cmake, targets)


def cmake_commands(build, configuration):
    """The commands for what is linked into the firmware, of CMake's build in the folder `build`."""
    targets = (build / "link_closure/app/targets.txt").read_text().split()
    return common.cmake_commands(build, configuration=configuration, wanted=targets)


class Check:
    def __init__(self, options):
        self.options = options
        self.jobs = str(options.jobs)
        self.robin = common.Robin(options)
        self.scratch = options.scratch.resolve() / "firmware"

    def cmake(self, *configurations):
        """The folder of CMake's build, in which these configurations are built."""
        build = self.options.cmake.resolve()
        common.configured(build)
        need(
            (build / "link_closure/app/targets.txt").is_file(),
            f"--cmake: {build} is not a build of the firmware",
        )
        for configuration in configurations:
            CMake(build).compile(configuration, self.jobs)
        return build

    def build(self, name):
        self.robin.build(f"{name}:app")
        return ROOT / ".robin/out" / name / "app.link.json"

    def flags(self):
        cmake = self.cmake()
        for name in BUILDS:
            print(f"{name}: ", end="", flush=True)
            count = compare_build(self.robin, name, cmake)
            print(f"{name}: {count} generated files are the same")

    def other_options(self):
        """Tries CHOICES, and each list of the bench's cases."""
        manifest = tomllib.loads((ROOT / "robin.toml").read_text())
        cases = manifest["option"]["dsp_bench_cases"]["values"]
        choices = CHOICES + [
            {"dsp_bench": "on", "dsp_bench_cases": case} for case in cases
        ]
        count = min(3, self.options.jobs)
        trees = [CMake(self.scratch / f"cmake-{i}") for i in range(count)]
        for tree in trees:  # what an earlier run has set must not stay
            shutil.rmtree(tree.build, ignore_errors=True)

        def tried(tree, choice):
            tree.configure(cmake_settings(choice))
            chosen = [f"{name}={value}" for name, value in choice.items()]
            for name in BUILDS:
                try:
                    compare_build(self.robin, name, tree.build, choice)
                except SystemExit as failure:
                    return f"{name} with {' '.join(chosen)}: {failure}"

        def work(i):
            return [tried(trees[i], choice) for choice in choices[i::count]]

        with concurrent.futures.ThreadPoolExecutor(count) as pool:
            failures = [
                failure
                for found in pool.map(work, range(count))
                for failure in found
                if failure
            ]
        need(not failures, "\n".join(failures))
        print(
            f"with {len(choices)} choices of options, all builds have CMake's flags and generated files"
        )

    def images(self):
        names = [name for name in BUILDS if name != "firmware-debug"]
        cmake, firmware = (
            self.cmake(*(BUILDS[name] for name in names)),
            Firmware(self.scratch),
        )
        kept = self.scratch / "images"
        kept.mkdir(exist_ok=True)

        def link(name):
            """Links the image with CMake's libraries, with the same objects in Robin's order, and with Robin's.

            All else is the same, also the order of the libraries."""
            listed, folder = lists[name], self.scratch / f"cargo-{name}"
            made = []
            files = {
                "cmake": cmake_list(cmake, BUILDS[name], firmware, listed),
                "cmake-reordered": reordered_list(
                    cmake, BUILDS[name], firmware, listed
                ),
                "robin": listed,
            }
            for who, file in files.items():
                image = kept / f"{name}-{who}.elf"
                references = references_of(image)
                references.unlink(missing_ok=True)
                shutil.copyfile(
                    firmware.link(file, folder, self.jobs, references), image
                )
                linking.check(image, is_bench=False)
                made.append(image)
            return made

        lists = {name: self.build(name) for name in names}
        for listed in lists.values():
            compiler = (ROOT / json.loads(listed.read_text())["compiler"]).resolve()
            need(
                compiler == Path(firmware.compiler()).resolve(),
                f"Robin compiled with {compiler}, not the linker's",
            )
        with concurrent.futures.ThreadPoolExecutor() as pool:
            images = dict(zip(names, pool.map(link, names)))
        for name, (cmake_image, reordered, _) in images.items():
            print(
                f"{name}: what the order of the objects in CMake's libraries changes:"
            )
            same_image(
                firmware, name, cmake_image, reordered, "CMake's in Robin's order"
            )
        differ = [
            name for name in names if not same_image(firmware, name, *images[name][1:])
        ]
        differ += [
            name
            for name in names
            if not same_contents(firmware, name, *images[name][1:])
        ]
        need(not differ, f"these images are not like CMake's: {differ}")
        print(f"the images are in {kept}")

    def debug(self):
        cmake = self.cmake("Debug")
        listed = json.loads(self.build("firmware-debug").read_text())
        ours = robin_objects(listed, Firmware(self.scratch), self.scratch / "objects")
        their = cmake_objects(cmake, "Debug")
        need(
            set(ours) == set(their),
            f"only one has an object of {sorted(set(ours) ^ set(their))}",
        )
        differ = {name: differences(their[name], ours[name]) for name in ours}
        differ = {name: found for name, found in differ.items() if found}
        for name, found in differ.items():
            print(f"{name}: {'; '.join(found[:4])}")
        need(
            not differ,
            f"{len(differ)} of {len(ours)} objects of the debug build are not like CMake's",
        )
        print(f"the debug build's {len(ours)} objects have the code of CMake's")


def cmake_list(build, configuration, firmware, listed):
    """A link list like `listed`, but of CMake's libraries."""
    text = json.loads(listed.read_text())
    folder = listed.parent / "cmake"
    archives = listed_archives(build, configuration, firmware, folder)
    ours = {short(entry["target"]) for entry in text["archives"]}
    need(ours == set(archives), f"only one links {sorted(ours ^ set(archives))}")
    for entry in text["archives"]:
        entry["path"] = str(archives[short(entry["target"])])
    text["objects"] = []  # that is `import std`, whose object CMake leaves out
    file = folder / "app.link.json"
    file.write_text(json.dumps(text))
    return file


# Functions that read variables at offsets which depend on the folder of the build, also with CMake alone, and by how
# many bytes that changes their sizes. The README has the reason.
BY_FOLDER = {
    "_ZN12FlashStorage12readSettingsEv": 0,
    "_ZN12FlashStorage13resetSettingsEv": 4,
    "_ZN12FlashStorage13writeSettingsEv": 0,
}
# What follows such a function is aligned, so their section can change by up to this much.
PADDING = {".text": 16}


def reordered_list(build, configuration, firmware, listed):
    """A link list like `listed`, but with CMake's objects, which its libraries have in Robin's order.

    What ThinLTO inlines and which of several equal functions is kept depend on that order."""
    text = json.loads(listed.read_text())
    folder = listed.parent / "cmake-reordered"
    theirs = cmake_objects(build, configuration)
    names = {
        path: name
        for name, path in robin_objects(text, firmware, folder / "robin").items()
    }
    need(
        set(names.values()) == set(theirs),
        f"only one has {sorted(set(names.values()) ^ set(theirs))}",
    )
    for entry in text["archives"]:
        command = [firmware.archiver(), "t", ROOT / entry["path"]]
        members = subprocess.run(
            command, capture_output=True, text=True, check=True
        ).stdout.split()
        archive = folder / entry["target"] / Path(entry["path"]).name
        archive.parent.mkdir(parents=True, exist_ok=True)
        archive.unlink(missing_ok=True)
        # `q`, since `r` would have one object replace another of the same name.
        objects_ = [
            theirs[names[folder / "robin" / entry["target"] / member]]
            for member in members
        ]
        subprocess.run([firmware.archiver(), "qcs", archive, *objects_], check=True)
        entry["path"] = str(archive)
    text["objects"] = []
    file = folder / "app.link.json"
    file.write_text(json.dumps(text))
    return file


def references_of(image):
    """Where the same image is that has the references in it."""
    return image.with_name(f"{image.stem}.references.elf")


def same_image(firmware, name, cmake, robin, who="Robin's"):
    """Whether the two have the same sections and symbols. Tells what is not."""
    theirs, ours = firmware.sections(cmake), firmware.sections(robin)
    need(theirs and ours, f"{name}: there are no sections to compare")
    good, padded = True, {}
    for section in sorted(theirs.keys() | ours.keys()):
        (_, was), (_, now) = theirs.get(section, (0, 0)), ours.get(section, (0, 0))
        if was != now:
            if 0 < abs(was - now) <= PADDING.get(section, 0):
                padded[section] = now - was
            else:
                good = False
            print(f"{name}: {section} has {now} bytes in {who}, and {was} in CMake's")
    theirs, ours = firmware.symbols(cmake), firmware.symbols(robin)
    need(theirs and ours, f"{name}: there are no symbols to compare")
    for symbol, most in BY_FOLDER.items():
        (was,), (now,) = (
            [row for row in rows if row[0] == symbol] for rows in (theirs, ours)
        )
        if was != now and was[2:] == now[2:] and abs(was[1] - now[1]) <= most:
            print(
                f"{name}: {symbol} has {now[1]} bytes in {who}, and {was[1]} in CMake's, as the README explains"
            )
            del theirs[was], ours[now]
            if (now[1] - was[1]) * padded.get(".text", 0) > 0:
                del padded[".text"]
    good = good and not padded  # only such a function explains it
    for only, extra in ((who, ours - theirs), ("CMake's", theirs - ours)):
        for (symbol, size, kind, where), count in sorted(extra.items()):
            good = False
            print(
                f"{name}: only {only} has {count} of {symbol} ({kind}, {size} bytes in {where})"
            )
    if good:
        print(
            f"{name}: has the {ours.total()} other symbols, the sections and the memory of CMake's"
        )
    return good


def same_contents(firmware, name, cmake, robin):
    """Whether all that the device gets is the same, wherever it is. Tells what is not."""
    images = []
    for path in (cmake, robin):
        kept = {
            section: (at, data)
            for section, at, data in firmware.loaded(references_of(path))
        }
        for section, at, data in firmware.loaded(path):
            need(
                kept.get(section) == (at, data),
                f"{path}: {section} is not what was linked",
            )
        images.append(Image(references_of(path).read_bytes()))
    good = True
    theirs, ours = (image.things() for image in images)
    need(theirs and ours, f"{name}: there are no contents to compare")
    for symbol, most in BY_FOLDER.items():
        (was,), (now,) = (
            [row for row in rows if row[0] == symbol] for rows in (theirs, ours)
        )
        # What they refer to is the same, but not from where.
        to = [sorted(map(repr, (what for _, *what in row[4]))) for row in (was, now)]
        if (
            was != now
            and was[2] == now[2]
            and to[0] == to[1]
            and abs(was[1] - now[1]) <= most
        ):
            print(
                f"{name}: {symbol} has other offsets than CMake's, as the README explains"
            )
            del theirs[was], ours[now]
    for only, extra in (("Robin's", ours - theirs), ("CMake's", theirs - ours)):
        for (symbol, size, where, *_), count in list(extra.items())[:20]:
            print(
                f"{name}: only {only} has {count} of {symbol} with these contents ({size} bytes in {where})"
            )
        good = good and not extra
    for what, (was, now) in {
        "functions are unwound": [image.unwinding() for image in images],
        "pieces without a name are there": [image.rest() for image in images],
    }.items():
        need(was and now, f"{name}: there is nothing to compare of which {what}")
        if was != now:
            good = False
            print(
                f"{name}: {(now - was).total()} {what} in another way than in CMake's: {list(now - was)[:2]}"[
                    :1000
                ]
            )
        else:
            print(f"{name}: {now.total()} {what} as in CMake's")
    if good:
        print(
            f"{name}: the {ours.total()} other things in it have the contents of CMake's"
        )
    return good


def robin_objects(listed, firmware, objects_folder):
    """{what `common.unit` calls the source: its object} of the libraries in a link list."""
    shutil.rmtree(objects_folder, ignore_errors=True)
    found = {}
    for archive in listed["archives"]:
        folder = objects_folder / archive["target"]
        folder.mkdir(parents=True)
        subprocess.run(
            [firmware.archiver(), "x", ROOT / archive["path"]], cwd=folder, check=True
        )
        for path in folder.iterdir():
            source = path.name.removesuffix(".o").replace("__", "/")
            if not (ROOT / source).is_file():
                [made] = [
                    *ROOT.glob(f".robin/gen/*/{source}"),
                    *ROOT.glob(f".robin/fetch/{source}"),
                ]
                source = made.relative_to(ROOT).as_posix()
            name = common.unit(source, common.robin_name)
            need(name not in found, f"two libraries have {name}")
            found[name] = path
    return found


def cmake_objects(build, configuration):
    """The same for what CMake's build links into the firmware."""
    targets = (build / "link_closure/app/targets.txt").read_text().split()
    found, rename = {}, common.cmake_name(build)
    for entry in json.loads((build / "compile_commands.json").read_text()):
        target = re.search(r"CMakeFiles/([^/]+)\.dir/", entry["output"])
        if target[1] in targets and f"/{configuration}/" in entry["output"]:
            name = common.unit(entry["file"], rename)
            need(name not in found, f"two targets have {name}")
            found[name] = build / entry["output"]
    return found


def differences(theirs, ours):
    """What the code of two objects differs in."""
    theirs, ours = (objects.contents(path.read_bytes()) for path in (theirs, ours))
    if theirs == ours:
        return []
    was, now = ({row[0] for row in rows} for rows in (theirs, ours))
    if was != now or len(theirs) != len(ours):
        return [f"only one has {name}" for name in sorted(was ^ now)] or [
            "another number of sections"
        ]
    return [
        f"{a[0]} has {b[1]} bytes, and CMake's {a[1]}"
        if a[1] != b[1]
        else f"{a[0]} has other contents"
        for a, b in zip(theirs, ours)
        if a != b
    ]


def main():
    parser = common.arguments(__doc__)
    parser.add_argument("--parts", nargs="+", choices=PARTS, default=PARTS)
    parser.add_argument(
        "--flags-only",
        action="store_const",
        const=["flags"],
        dest="parts",
        help="only that part",
    )
    note = "CMake's build of the firmware, which has to be configured (default: build)"
    parser.add_argument("--cmake", type=Path, default=ROOT / "build", help=note)
    options = parser.parse_args()
    check = Check(options)
    parts = {
        "flags": check.flags,
        "options": check.other_options,
        "images": check.images,
        "debug": check.debug,
    }
    for name in options.parts:
        parts[name]()
    print("all checks passed")


if __name__ == "__main__":
    main()
