"""What these scripts share: running Robin, and comparing flags with those of CMake's build."""

import argparse
import collections
import fnmatch
import functools
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
# Flags whose value is the next argument.
WITH_VALUE = {
    "-isystem",
    "-I",
    "-iquote",
    "-include",
    "-Xclang",
    "-resource-dir",
    "-x",
    "-o",
    "-c",
    "-MT",
    "-MF",
}
# About where the results go, not what they are.
OUTPUTS = {"-o", "-c", "-MD", "-MT", "-MF"}
# Of each of these, only the last on a command line counts.
ONE_OF = [
    re.compile(pattern)
    for pattern in (r"-O\w*", r"-flto=\w+|-fno-lto", r"-marm|-mthumb")
]
# These change what many warnings do.
WHOLE_GROUPS = (
    "-w",
    "-W",
    "-Wall",
    "-Wextra",
    "-Wpedantic",
    "-Weverything",
    "-Werror",
    "-Wno-error",
)
# What CMake compiles besides: the modules it compiles again for some of their users.
OTHERS = re.compile(r"CMakeFiles/([^/]*@synth_\d+|__cmake_cxx_std_\d+)\.dir/")


def unpack(archiver, archive, folder):
    """Puts the objects of `archive`, a path, in `folder`. Robin's archives on Linux are thin: they only name theirs."""
    with archive.open("rb") as file:
        is_thin = file.read(8) == b"!<thin>\n"
    if not is_thin:
        subprocess.run([archiver, "x", archive], cwd=folder, check=True)
        return
    listed = subprocess.run(
        [archiver, "t", archive], capture_output=True, text=True, check=True
    )
    for path in map(Path, listed.stdout.splitlines()):
        shutil.copyfile(path, folder / path.name)


def need(condition, message):
    if not condition:
        sys.exit(f"FAILED: {message}")


def arguments(doc):
    """A parser with what all these scripts take."""
    parser = argparse.ArgumentParser(description=doc.splitlines()[0])
    parser.add_argument(
        "--robin", default="robin", help="the program, if not the one on the PATH"
    )
    parser.add_argument(
        "--scratch",
        type=Path,
        default=ROOT / ".robin/compare",
        help="where to keep files",
    )
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    return parser


class Robin:
    """Runs Robin in this checkout."""

    def __init__(self, options, settings=None):
        self.program = shutil.which(options.robin)
        need(
            self.program,
            f"there is no program {options.robin}; docs/dev/robin.md says how to get it",
        )
        self.jobs = str(options.jobs)
        self.environment = {**os.environ, **(settings or {})}

    def __call__(self, *args, apart=True):
        """Its errors come with the rest of what it says, unless they are to be `apart`."""
        errors = subprocess.PIPE if apart else subprocess.STDOUT
        command = [self.program, *args, "-C", str(ROOT)]
        # A test says why it failed in whatever bytes it likes.
        return subprocess.run(
            command,
            env=self.environment,
            stdout=subprocess.PIPE,
            stderr=errors,
            text=True,
            errors="replace",
            check=False,
        )

    def build(self, *targets):
        done = self("build", *targets, "-j", self.jobs)
        need(
            done.returncode == 0,
            f"robin build {' '.join(targets)}:\n{(done.stdout + done.stderr)[-8000:]}",
        )


def configured(build):
    """Fails if `build` is not CMake's build of something in this checkout."""
    cache = build / "CMakeCache.txt"
    need(cache.is_file(), f"there is no CMake build in {build}")
    home = re.search(
        r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$", cache.read_text(), re.MULTILINE
    )
    need(
        Path(home[1]).is_relative_to(ROOT),
        f"{build} is a build of {home[1]}, which is not in this checkout",
    )


def in_effect(flags):
    """`flags` without those of which a later one takes the place."""
    last = {}
    for at, flag in enumerate(flags):
        for one_of in ONE_OF:
            if one_of.fullmatch(flag):
                last[one_of] = at
    return [
        flag
        for at, flag in enumerate(flags)
        if all(last[o] == at for o in ONE_OF if o.fullmatch(flag))
    ]


def flags_of(args, rename):
    """A command's flags, each as one string, with paths renamed so that both builds' can be compared."""
    flags, args = [], iter(args)
    for arg in args:
        name, value = arg, None
        for option in WITH_VALUE:
            if arg == option:
                value = next(args)
            elif option in ("-isystem", "-I", "-iquote", "-include") and arg.startswith(
                option
            ):
                name, value = option, arg.removeprefix(option)
        if name in OUTPUTS:
            continue
        value = rename(value) if value is not None else None
        flags.append(rename(name) if value is None else f"{name} {value}")
    return in_effect(flags)


def robin_name(path):
    path = re.sub(r"\.robin/gen/[0-9a-f]+/overlay", "std_overlay", path)
    path = re.sub(r"\.robin/gen/[0-9a-f]+", "generated", path)
    path = path.replace(".robin/fetch/", "fetch/").replace(
        ".robin/tc/host/root", "clang"
    )
    path = path.replace(".robin/tc/device/runtimes", "runtimes")
    return os.path.normpath(path) if "/" in path else path


def cmake_name(build):
    names = {"cppspec": "cppspec", "cxx-prettyprint": "prettyprint"}

    def rename(path):
        path = re.sub(r"[^=]*/llvm-runtimes", "runtimes", path)
        path = path.replace(f"{build}/std_module/", "generated/").replace(
            f"{build}/std_overlay", "std_overlay"
        )
        path = re.sub(
            rf"{re.escape(str(build))}/(libs/|src/)?serialization/generated",
            "generated",
            path,
        )
        path = path.replace(f"{build}/scenes_spec/entries.cpp", "generated/entries.cpp")
        if path == str(ROOT):
            return "."
        path = re.sub(
            rf"{re.escape(str(build))}/(libs/|src/)?ui/l10n/generated",
            "generated",
            path,
        )
        path = path.replace(f"{build}/generated/test_paths.cpp", "robin/test_paths.cpp")
        path = path.replace(
            f"{build}/scenes_spec/app_object_dir.cpp", "robin/app_object_dir.cpp"
        )
        path = re.sub(
            rf"{re.escape(str(build))}/_deps/([\w-]+)-src",
            lambda m: f"fetch/{names.get(m[1], m[1])}",
            path,
        )
        path = path.replace(
            f"{build}/app/CMakeFiles/deluge_app.dir", ".robin/out/objects"
        )
        path = path.replace(f"{build}/got", ".robin/out/got").replace(
            f"{build}/", "cmake/"
        )
        path = path.replace(f"{ROOT}/", "").replace(f'"{ROOT}"', '"."')
        # A folder, or a define that names one.
        name, quote, value = path.partition('="')
        if quote:
            return f'{name}="{os.path.normpath(value[:-1])}"'
        return os.path.normpath(path) if "/" in path else path

    return rename


def unit(source, name):
    """What names a source in both builds: its path, or for a generated one, what it is made of."""
    path = ROOT / source
    if re.search(r"_unity_\d+\.cpp$|/unity_\d+_cxx\.cxx$", str(path)):
        return "batch of " + " ".join(
            name(p) for p in re.findall(r'#include "(.*)"', path.read_text())
        )
    if str(path).endswith("main.cpp") and "constexpr SpecEntry" in path.read_text():
        return "main of " + " ".join(
            sorted(
                re.findall(
                    r"^int (\w+)\(int, char\*\*\);", path.read_text(), re.MULTILINE
                )
            )
        )
    return name(source)


def cmake_commands(build, unused=(), configuration="Debug", wanted=None):
    """{source: the lists of flags it is compiled with}, of one `configuration` where there are several.

    Without what belongs to the targets `unused`, or only what belongs to those `wanted`.
    """
    unused = tuple(f"CMakeFiles/{name}.dir/" for name in unused)
    if wanted is not None:
        wanted = tuple(f"CMakeFiles/{name}.dir/" for name in wanted)
    name = cmake_name(build)
    found = collections.defaultdict(set)
    for entry in json.loads((build / "compile_commands.json").read_text()):
        command = entry["command"]
        if (
            ("CMAKE_INTDIR" not in command or f"/{configuration}/" in command)
            and not (
                OTHERS.search(command) or any(target in command for target in unused)
            )
            and (wanted is None or any(target in command for target in wanted))
        ):
            args = shlex.split(command)[1:]
            found[unit(entry["file"], name)].add(tuple(flags_of(args, name)))
    # `Headers` cannot look into these folders of the build, which `cmake_name` renamed. They must not have any.
    for folder in {
        folder
        for ways in found.values()
        for flags in ways
        for folder in include_folders(flags)
    }:
        if folder.startswith("cmake/"):
            of_cmake = build / folder.removeprefix("cmake/")
            headers = [
                path
                for path in of_cmake.rglob("*")
                if path.suffix in (".h", ".hh", ".hpp", ".inc", ".def")
            ]
            need(
                not headers,
                f"there are headers in CMake's {of_cmake}, as {headers[:1]}",
            )
    return found


def queried(robin, build, targets, options=()):
    """What `robin query` says of these targets and all they need."""
    done = robin(
        "query", build, *targets, *(f"--option={option}" for option in options)
    )
    need(done.returncode == 0, f"robin query:\n{done.stderr[-8000:]}")
    return json.loads(done.stdout)["targets"].values()


def missing_tests(robin, build, ran):
    """The tests that `build` declares and that are not among the names in `ran`. The checks ask this rather than count
    the tests: a count goes stale with each spec added, and a test left out of a report would pass unseen."""
    done = robin("query", build)
    need(done.returncode == 0, f"robin query:\n{done.stderr[-8000:]}")
    return sorted(json.loads(done.stdout)["tests"].keys() - set(ran))


def commands_of(targets):
    """The commands for the sources of `targets`, which `queried` returned.

    It names each source by itself, whatever batch it is in."""
    found = collections.defaultdict(set)
    for target in targets:
        for source in target["sources"]:
            found[unit(source["path"], robin_name)].add(
                tuple(flags_of(source["flags"], robin_name))
            )
    return found


def without_batches(commands):
    """`commands`, with each batch's sources by themselves."""
    found = collections.defaultdict(set)
    for name, flags in commands.items():
        for source in (
            name.removeprefix("batch of ").split()
            if name.startswith("batch of ")
            else [name]
        ):
            found[source] |= flags
    return found


def generated_by(targets):
    """The names of the folders in .robin/gen that `targets`, which `queried` returned, read."""
    words = [
        w
        for target in targets
        for source in target["sources"]
        for w in (source["path"], *source["flags"])
    ]
    return {
        found[1]
        for word in words
        if (found := re.search(r"\.robin/gen/([0-9a-f]+)", word))
    }


def compare_generated(build, targets):
    """Compares the files that both builds generate for `targets`, which `queried` returned. Returns how many.

    Flags do not tell what is in them. The main files of the tests and what is compiled together are left out: what
    they have is part of what `unit` calls them."""

    def made(path):
        return next(
            (
                there
                for at in ("", "src/", "libs/")
                if (there := build / at / path).exists()
            ),
            build / path,
        )

    same = {
        "serialization/release_version.h": made(
            "serialization/generated/serialization/release_version.h"
        ),
        "id.cppm": made("ui/l10n/generated/id.cppm"),
        "english_table.cpp": made("ui/l10n/generated/english_table.cpp"),
    }
    folders = generated_by(targets)
    count = 0
    for folder in (ROOT / ".robin/gen").iterdir():
        if folder.name not in folders:
            continue
        for path in (path for path in folder.rglob("*") if path.is_file()):
            name = path.relative_to(folder).as_posix()
            if re.fullmatch(r"\w*main\.cpp|\w+_unity_\d+\.cpp|std\.d", name):
                continue
            if name == "entries.cpp":  # CMake's has comments too
                need(
                    (build / "scenes_spec/entries.cpp").is_file(),
                    f"CMake has no {name}, to compare with {path}",
                )
                code = [
                    re.findall(r"^[^/ *\n].*", file.read_text(), re.MULTILINE)
                    for file in (path, build / "scenes_spec/entries.cpp")
                ]
                need(code[0] == code[1], f"{name} is not the same as CMake's")
                count += 1
                continue
            overlay = name.removeprefix("overlay/")
            theirs = (
                build / "std_overlay" / overlay
                if overlay != name
                else same.get(name, build / "std_module" / name)
            )
            if overlay != name and not theirs.exists():
                expected = f"#pragma clang system_header\n#include_next <{overlay}>\n"  # as std_module.py says
            else:
                need(theirs.exists(), f"CMake has no {theirs}, to compare with {path}")
                expected = theirs.read_text()
            need(
                path.read_text() == expected,
                f"{name} is not the same as CMake's {theirs}",
            )
            count += 1
    need(count, "there are no generated files to compare")
    return count


def tables(headings):
    """The rows of the tables of flags in the README under `headings`: [(who passes it, the flag's pattern, where)].

    `where` has the patterns of the sources a row is about, and of those among them that it is not about."""
    sections = {
        text.splitlines()[0]: text
        for text in (HERE / "README.md").read_text().split("\n### ")[1:]
    }
    need(set(headings) <= sections.keys(), f"the README has not all of {headings}")
    found = []
    for name in headings:
        rows = re.findall(
            r"^\| `(.+?)` \| (Robin|CMake) \| (.+?) \| .+ \|$",
            sections[name],
            re.MULTILINE,
        )
        need(
            len(rows) == len(re.findall(r"^\| `", sections[name], re.MULTILINE)),
            f"cannot read the table {name!r}",
        )
        found.append([])
        for flag, who, where in rows:
            what, _, but = where.partition(" but ")
            patterns = tuple(
                tuple(re.findall(r"`(.+?)`", part)) for part in (what, but)
            )
            if words := {"all": ("*",), "batches": ("batch of *",)}.get(what):
                patterns = (words, patterns[1])
            need(patterns[0], f"where is `{flag}`? {where}")
            found[-1].append((who, flag, patterns))
    return found


def is_about(where, source):
    """Whether a row is about this source, or for a batch, about all in it."""
    what, but = where

    def one(name):
        return any(fnmatch.fnmatchcase(name, p) for p in what) and not any(
            fnmatch.fnmatchcase(name, p) for p in but
        )

    parts = (
        source.removeprefix("batch of ").split()
        if source.startswith("batch of ")
        else [source]
    )
    return one(source) or all(map(one, parts))


def listed(rows, who, flag, source):
    """The row of `rows` that has this difference."""
    return next(
        (
            row
            for row in rows
            if row[0] == who
            and fnmatch.fnmatchcase(flag, row[1])
            and is_about(row[2], source)
        ),
        None,
    )


@functools.cache
def subject(flag):
    """What a flag is about. Of several about the same, the order counts."""
    if folder := re.match(r"-(isystem|include|I)(?= )", flag):
        return folder[0]
    if macro := re.match(r"-[DU]([^=]+)", flag):
        return "-D" + macro[1]
    if flag.startswith("-O"):
        return "-O"
    if option := re.match(r"-([fmW])(?:no-)?(?:error=(?:no-)?)?([^=]+)", flag):
        return "-" + option[1] + option[2]
    return "-g" if re.match(r"-g(gdb)?\d?$", flag) else re.sub(r"=.*", "", flag)


def by_subject(flags, common_):
    """{subject: the flags about it, in their order}, of those in `common_`.

    Each of WHOLE_GROUPS changes what many warnings do, so it counts among the flags about each warning."""
    first, last = list(dict.fromkeys(flags)), list(dict.fromkeys(reversed(flags)))[::-1]
    found = collections.defaultdict(list)
    for flag in (
        flag
        for flag in first
        if flag.startswith(("-I ", "-isystem ", "-include ")) and flag in common_
    ):
        found[subject(flag)].append(
            flag
        )  # of a folder that is there twice, the first counts
    rest = [
        flag
        for flag in last
        if not flag.startswith(("-I ", "-isystem ", "-include ")) and flag in common_
    ]
    about = {subject(flag) for flag in rest if flag not in WHOLE_GROUPS}
    for name in about:
        whole = WHOLE_GROUPS if name.startswith("-W") else ()
        found[name] = [
            flag
            for flag in rest
            if flag in whole or subject(flag) == name and flag not in WHOLE_GROUPS
        ]
    found["-W"] = [flag for flag in rest if flag in WHOLE_GROUPS]
    return found


class Headers:
    """What is in the folders that Robin's flags name."""

    def __init__(self):
        self.found, self.shared = {}, {}

    def __call__(self, name):
        if name not in self.found:
            places = {
                "std_overlay": ".robin/gen/*/overlay",
                "generated": ".robin/gen/*",
            }
            place = places.get(name) or re.sub(r"^fetch/", ".robin/fetch/", name)
            place = re.sub(r"^runtimes/", ".robin/tc/device/runtimes/", place)
            place = re.sub(r"^clang/", ".robin/tc/host/root/", place)
            folders = list(ROOT.glob(place))
            # Deluge names some folders of its own that do not exist, and `cmake_commands` looks at those of its build.
            # Only a Mac's Clang has that of its libc++, as the README says.
            expected = place != name and name != "clang/share/libc++/v1"
            need(
                folders or not expected,
                f"there is no folder {place}, which a flag names",
            )
            self.found[name] = {
                os.path.normpath(os.path.join(os.path.relpath(at, folder), file))
                for folder in folders
                for at, _, files in os.walk(folder, followlinks=True)
                for file in files
                if re.fullmatch(r"\w[^.]*\.(h|hh|hpp|inc|def|ipp|tpp)|[a-z\d_]+", file)
            }
        return self.found[name]

    def both(self, *folders):
        """The first header that both folders have, or None."""
        pair = tuple(sorted(folders))
        if pair not in self.shared:
            self.shared[pair] = min(self(pair[0]) & self(pair[1]), default=None)
        return self.shared[pair]

    def in_both(self, mine, other):
        """A header that two folders have which are in another order in `mine` than in `other`."""
        mine, other = (
            [flag.split(" ", 1)[1] for flag in flags] for flags in (mine, other)
        )
        for at, one in enumerate(mine):
            for two in mine[at + 1 :]:
                if other.index(two) < other.index(one) and (
                    both := self.both(one, two)
                ):
                    return f"{one} and {two}, which both have {both}"
        return None

    def hiding(self, mine, other):
        """Where a folder that only `mine` has comes before one of both and hides a header of it, or None."""
        mine, other = include_folders(mine), set(include_folders(other))
        for at, one in enumerate(mine):
            for two in mine[at + 1 :] if one not in other else ():
                if two in other and (both := self.both(one, two)):
                    return f"{one}, which only one names, comes before {two}, and both have {both}"
        return None


def include_folders(flags):
    """The folders that `flags` name for headers, in the order in which the compiler looks there."""
    found = [
        flag.split(" ", 1)[1]
        for kind in ("-I ", "-isystem ")
        for flag in flags
        if flag.startswith(kind)
    ]
    return list(dict.fromkeys(found))


def out_of_order(mine, other, headers):
    """[(what is about the same in both, but in another order, and a reason)]."""
    hiding = [
        found
        for pair in ((mine, other), (other, mine))
        if (found := headers.hiding(*pair))
    ]
    common_ = set(mine) & set(other)
    mine, other = by_subject(mine, common_), by_subject(other, common_)
    found = hiding
    for name in mine:
        if mine[name] == other[name]:
            continue
        if name in ("-I", "-isystem"):
            if both := headers.in_both(mine[name], other[name]):
                found.append(both)
        else:
            found.append(f"{' '.join(mine[name])}, and CMake's {' '.join(other[name])}")
    return found


def compare_flags(ours, theirs, headings, always="For a computer", quiet=False):
    """Fails for a difference that the README has in none of its tables under `always` and `headings`.

    Also if those about the same are in another order."""
    theirs = without_batches(theirs)
    need(ours, "there are no sources to compare")
    need(
        set(ours) == set(theirs), f"only one compiles {sorted(set(ours) ^ set(theirs))}"
    )
    rows = [row for table in tables([always, *headings]) for row in table]
    used, unknown, orders = (
        set(),
        collections.defaultdict(list),
        collections.defaultdict(list),
    )
    headers = Headers()

    def differences(source, mine, other):
        """[(who, flag, the README's row for it)] of the flags that only one of the two has."""
        both = (("Robin", set(mine) - set(other)), ("CMake", set(other) - set(mine)))
        return [
            (who, flag, listed(rows, who, flag, source))
            for who, flags in both
            for flag in flags
        ]

    for source in ours:
        # Several programs may compile a source, each in its own way. Each way must be the other build's too.
        pairs = [[(mine, other) for other in theirs[source]] for mine in ours[source]]
        pairs += [[(mine, other) for mine in ours[source]] for other in theirs[source]]
        for choices in pairs:
            tried = [
                (differences(source, *pair), out_of_order(*pair, headers))
                for pair in choices
            ]
            differ, order = min(
                tried,
                key=lambda d: (sum(not row for *_, row in d[0]) + len(d[1]), len(d[0])),
            )
            for who, flag, row in differ:
                if row:
                    used.add(row)
                else:
                    unknown[who, flag].append(source)
            for what in order:
                orders[what].append(source)
    lines = [
        f"  only {who} passes `{flag}`: {len(of)} times, as for {of[0]}"
        for (who, flag), of in unknown.items()
    ]
    lines += [
        f"  in another order: {what}: {len(of)} times, as for {of[0]}"
        for what, of in orders.items()
    ]
    need(
        not lines,
        "differences that the README does not list:\n" + "\n".join(sorted(lines)),
    )
    if not quiet:
        print(
            f"{len(ours)} sources have CMake's flags, but for the README's {len(used)}"
        )
