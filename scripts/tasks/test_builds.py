"""The build products tests declare in tests/registry.toml's `builds`, and how to make them.

A test names what it needs; the runner builds the union of a selection's products once, in dependency order, before
running any of them. No test builds a product itself, so none can run against a stale one: `host-app` always runs
its ninja step, which is a no-op when nothing changed, before anything links its objects.

A ctest entry's own tree is not a product here: its runner configures and builds it.
"""

import os
import re
import shutil
import subprocess
import sys
from collections.abc import Mapping
from dataclasses import dataclass, field
from pathlib import Path

import link_closure
import llvm_root

# The cargo target dir every cargo-built test and product shares. Cargo names a unit's outputs by its features and
# flags, so packages built with different features coexist; concurrent builds serialize on its lock. An environment
# variable a build script reads is not in that name: a unit built with it and without it is rebuilt in place each time
# the two alternate, and `cargo test` holds no lock while its doctests read the rlibs.
SHARED_TARGET_SUBDIR = Path("build") / "cargo-harness"
# The target dir of the tests that link the host test tree (DELUGE_CPP_TREE, which the sample-convert crate's build.rs
# reads), so they never rebuild a unit the other tests' doctests are reading.
CPP_TARGET_SUBDIR = Path("build") / "cargo-harness-cpp"
# The root workspace's profile golden_vt_render builds with (Cargo.toml's [profile.harness]); cargo puts its outputs
# in a directory of that name under the target dir (and under the target triple, for a cross build).
HARNESS_PROFILE = "harness"
# cargo's arguments for golden_vt_render, from the repo root.
GOLDEN_CARGO_BUILD = [
    "cargo",
    "build",
    "-p",
    "golden_vt_render",
    "--profile",
    HARNESS_PROFILE,
]

# The C++ app's object closure for the Embassy host harnesses: the app, its libraries and the host BSP's C side,
# compiled for x86-64. Nothing links here; golden_vt_render's build script archives these objects.
HOST_APP_TREE = Path("build") / "host-app"
HOST_APP_ARM_TREE = Path("build") / "host-app-arm"
# The same closure compiled with AddressSanitizer and UBSan (DELUGE_SIM_SANITIZE), and the harness it links into.
HOST_APP_ASAN_TREE = Path("build") / "host-app-asan"
ASAN_TARGET_SUBDIR = Path("build") / "cargo-harness-asan"
# The same closure compiled with clang source coverage, and the harness it links into: what --record-reach and
# source_coverage.sh run. Continuous mode, because the harness ends with a bare exit_group syscall (golden_vt_render's
# hard_exit), so the profile runtime's at-exit write never runs; continuous mode keeps the counters in the file as
# they count.
COV_FLAGS = "-fprofile-instr-generate -fprofile-continuous -fcoverage-mapping"
COVERAGE_TREE = Path("build") / "coverage" / "host-app"
COVERAGE_TARGET = Path("build") / "coverage" / "target"
# The Rust target the ARM golden_vt_render is built for: 32-bit ARM Linux, hard float, run under qemu.
ARM_TARGET = "armv7-unknown-linux-gnueabihf"
# The CPU and FPU the arm-linux host app is compiled for (cmake/arm-linux-clang.cmake), which the build scripts' C++ in
# the ARM golden_vt_render gets too. cc names the target to clang by rustc's LLVM triple, `arm-unknown-linux-gnueabihf`,
# which carries no architecture: clang would take ARMv4T without NEON, and argon's NEON code would not compile.
ARM_CPU_FLAGS = "-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard"


def tree_compiler(tree: Path) -> str | None:
    """The C++ compiler the CMake tree at `tree` was configured with, or None before its first configure finished.

    The cache holds it when the configure line chose it; a toolchain file sets it as a plain variable, which only the
    compiler record under CMakeFiles/<cmake version>/ keeps.
    """
    cache = tree / "CMakeCache.txt"
    if cache.is_file():
        found = re.search(
            r"^CMAKE_CXX_COMPILER:[A-Z]+=(.*)$",
            cache.read_text(errors="replace"),
            re.MULTILINE,
        )
        if found:
            return found.group(1)
    for record in sorted(tree.glob("CMakeFiles/*/CMakeCXXCompiler.cmake")):
        found = re.search(
            r'^set\(CMAKE_CXX_COMPILER "(.*)"\)$', record.read_text(), re.MULTILINE
        )
        if found:
            return found.group(1)
    return None


def same_compiler(a: str, b: str) -> bool:
    """Whether compilers `a` and `b`, each a path or a name looked up on PATH, are one binary."""
    return Path(shutil.which(a) or a).resolve() == Path(shutil.which(b) or b).resolve()


def needs_configure(tree: Path, source: Path, cxx: str | None = None) -> bool:
    """Whether the CMake tree at `tree` must be configured from `source` (with the C++ compiler `cxx`, a path or a name
    on PATH, if given): it has no finished configure, or one from another source directory (the source moved) or with
    another compiler. CMake refuses the first and keeps the old compiler for the second, so such a tree must be cleared
    first (configure_tree.py does, holding the tree's build lock)."""
    cache = tree / "CMakeCache.txt"
    if not cache.exists():
        return True
    home = re.search(
        r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$",
        cache.read_text(errors="replace"),
        re.MULTILINE,
    )
    same_source = home is not None and Path(home.group(1)).resolve() == source.resolve()
    configured = tree_compiler(tree)
    return not (
        same_source
        and configured is not None
        and (cxx is None or same_compiler(configured, cxx))
    )


# The lock every build of a tree holds exclusively and every reader of what it built holds shared: the gates run side by
# side, a link deletes an archive before it writes it again, and two ninja processes appending to one tree's deps log
# corrupt it. It lives inside the tree, and clearing the tree keeps it, so a holder's lock is always the file the next
# one opens.
TREE_BUILD_LOCK = ".build.lock"


def tree_build(tree: Path, argv: list[str]) -> list[str]:
    """`argv`, which builds in `tree`, holding the tree's build lock (none where there is no flock: macOS). The lock's
    descriptor is closed in `argv`, so nothing it starts in the background can keep the tree locked."""
    if shutil.which("flock") is None:
        return argv
    return ["flock", "-o", str(tree / TREE_BUILD_LOCK), *argv]


def tree_hold(tree: Path, argv: list[str]) -> list[str]:
    """`argv`, which reads what `tree` built, holding the tree's build lock shared: it waits for a build in progress and
    keeps builds off while it runs, beside any other reader (none where there is no flock: macOS)."""
    if shutil.which("flock") is None:
        return argv
    return ["flock", "-s", "-o", str(tree / TREE_BUILD_LOCK), *argv]


def clear_tree(tree: Path) -> None:
    """Remove everything in `tree` but its build lock, which the caller holds."""
    for entry in tree.iterdir():
        if entry.name == TREE_BUILD_LOCK:
            continue
        if entry.is_dir() and not entry.is_symlink():
            shutil.rmtree(entry)
        else:
            entry.unlink()


def test_compilers(env: Mapping[str, str] | None = None) -> dict[str, str]:
    """The C and C++ compilers the test trees build with: CC and CXX from `env` (the caller's, or a test entry's), else
    host_compilers()'s. A product that builds a test tree configures it with these, as the tree's own gates do."""
    env = os.environ if env is None else env
    host = llvm_root.host_compilers(env)
    return {name: env.get(name) or host[name] for name in ("CC", "CXX")}


def tree_cxx(tree: Path, env: Mapping[str, str]) -> str:
    """The C++ compiler a configure of `tree` takes in `env`: one with a toolchain file takes host_compilers()'s, which
    is what the toolchain files choose (cmake/arm-linux-clang.cmake), whatever CXX says; any other, test_compilers()'s."""
    if cache_entry(tree, "CMAKE_TOOLCHAIN_FILE"):
        return llvm_root.host_compilers(env)["CXX"]
    return test_compilers(env)["CXX"]


def configure_step(
    tree: Path, source: Path, cxx: str | None, cmake: list[str], cwd: Path
) -> "Step":
    """The step that configures `tree` from `source` with `cmake` (its `cmake -S … -B …` command), holding the tree's
    build lock and clearing the tree first when it cannot be reused (configure_tree.py)."""
    argv = [sys.executable, str(Path(__file__).with_name("configure_tree.py"))]
    argv += [str(tree), str(source)]
    if cxx is not None:
        argv += ["--cxx", cxx]
    return Step("configure", [*argv, "--", *cmake], cwd)


def cache_entry(tree: Path, name: str) -> str | None:
    """The value of the CMake tree at `tree`'s cache entry `name`, or None."""
    cache = tree / "CMakeCache.txt"
    if not cache.exists():
        return None
    found = re.search(
        rf"^{re.escape(name)}:[A-Z]+=(.*)$",
        cache.read_text(errors="replace"),
        re.MULTILINE,
    )
    return found.group(1) if found else None


def cache_has(tree: Path, name: str, value: str) -> bool:
    """Whether the CMake tree at `tree` has cache entry `name` set to `value`."""
    cache = tree / "CMakeCache.txt"
    if not cache.exists():
        return False
    pattern = rf"^{re.escape(name)}:[A-Z]+={re.escape(value)}$"
    return (
        re.search(pattern, cache.read_text(errors="replace"), re.MULTILINE) is not None
    )


# The host app's link takes what its tree's link closure lists (cmake/deluge_link_closure.cmake, written by
# src/platform/host/CMakeLists.txt); the closure's targets.txt names the targets that build it.
HOST_APP_CLOSURE = "app"


def host_app_targets(tree: Path) -> list[str]:
    """The targets a configured host-app tree builds for the app's link."""
    return link_closure.targets(tree, HOST_APP_CLOSURE)


@dataclass
class Step:
    what: str
    argv: list[str]
    cwd: Path
    env: dict[str, str] = field(default_factory=dict)


@dataclass
class Product:
    name: str
    deps: list[str]
    requires: list[str]
    # The environment every test that uses this product runs with.
    test_env: dict[str, str]

    def steps(self, root: Path) -> list[Step]:
        raise NotImplementedError

    def outputs(self, root: Path) -> list[Path]:
        """The files a test run needs from this product: what `dbt test --prebuilt` expects to find already built."""
        return []


def ninja_build(tree: Path) -> list[str]:
    """The command that builds the host-app targets in `tree`, as wide as CMAKE_BUILD_PARALLEL_LEVEL says when it is a
    positive count, else the generator's own default (every core, which a memory-capped build can't fit). It reads the
    tree's closure when it runs, after the configure step that writes it."""
    return [
        sys.executable,
        str(Path(__file__).with_name("build_closure.py")),
        str(tree),
        "--closures",
        HOST_APP_CLOSURE,
    ]


class HostApp(Product):
    def steps(self, root: Path) -> list[Step]:
        tree = root / HOST_APP_TREE
        steps = []
        cc = llvm_root.host_compilers()
        if needs_configure(tree, root / "src/platform/host", cc["CXX"]):
            # clang, because the firmware ships built with it: the host renders the golden masters record must take
            # the same code generation.
            steps.append(
                Step(
                    "configure",
                    [
                        "cmake",
                        "-S",
                        "src/platform/host",
                        "-B",
                        str(tree),
                        "-G",
                        "Ninja",
                        f"-DCMAKE_C_COMPILER={cc['CC']}",
                        f"-DCMAKE_CXX_COMPILER={cc['CXX']}",
                    ],
                    root,
                )
            )
        steps.append(Step("build", ninja_build(tree), root))
        return steps


class HostAppAsan(Product):
    """The host app compiled with AddressSanitizer and UBSan, for the sanitizer gates."""

    def steps(self, root: Path) -> list[Step]:
        tree = root / HOST_APP_ASAN_TREE
        steps = []
        cc = llvm_root.host_compilers()
        if needs_configure(tree, root / "src/platform/host", cc["CXX"]):
            steps.append(
                configure_step(
                    tree,
                    root / "src/platform/host",
                    cc["CXX"],
                    [
                        "cmake",
                        "-S",
                        "src/platform/host",
                        "-B",
                        str(tree),
                        "-G",
                        "Ninja",
                        f"-DCMAKE_C_COMPILER={cc['CC']}",
                        f"-DCMAKE_CXX_COMPILER={cc['CXX']}",
                        "-DDELUGE_SIM_SANITIZE=ON",
                    ],
                    root,
                )
            )
        steps.append(Step("build", ninja_build(tree), root))
        return steps


class HostAppCov(Product):
    """The host app compiled with clang source coverage."""

    def steps(self, root: Path) -> list[Step]:
        tree = root / COVERAGE_TREE
        steps = []
        cc = llvm_root.host_compilers()
        if needs_configure(tree, root / "src/platform/host", cc["CXX"]):
            steps.append(
                configure_step(
                    tree,
                    root / "src/platform/host",
                    cc["CXX"],
                    [
                        "cmake",
                        "-S",
                        "src/platform/host",
                        "-B",
                        str(tree),
                        "-G",
                        "Ninja",
                        f"-DCMAKE_C_COMPILER={cc['CC']}",
                        f"-DCMAKE_CXX_COMPILER={cc['CXX']}",
                        f"-DCMAKE_C_FLAGS={COV_FLAGS}",
                        f"-DCMAKE_CXX_FLAGS={COV_FLAGS}",
                    ],
                    root,
                )
            )
        steps.append(Step("build", ninja_build(tree), root))
        return steps


TEST_HOST_TREE = Path("build") / "test-host"
# The closures of the host test tree that Cargo tests link (DELUGE_CPP_TREE, the sample-convert crate's build.rs).
TEST_HOST_CLOSURES = ["sample_convert", "region_fill"]
TEST_ARM_TREE = Path("build") / "test-arm"
# dsp-diff's programs, which each test tree builds and its ctests run (tests/component/dsp-diff).
DSP_DIFF_TARGETS = ["dsp_diff_O0", "dsp_diff_O2"]


class TestHost(Product):
    """The host test tree's libraries that Cargo tests link and dsp-diff's host programs, configured as the unit gate
    configures the tree."""

    def steps(self, root: Path) -> list[Step]:
        tree = root / TEST_HOST_TREE
        steps = []
        cc = test_compilers()
        if needs_configure(tree, root / "tests/trees/host", cc["CXX"]):
            steps.append(
                configure_step(
                    tree,
                    root / "tests/trees/host",
                    cc["CXX"],
                    [
                        "cmake",
                        "-S",
                        "tests/trees/host",
                        "-B",
                        str(tree),
                        "-G",
                        "Ninja Multi-Config",
                        f"-DCMAKE_C_COMPILER={cc['CC']}",
                        f"-DCMAKE_CXX_COMPILER={cc['CXX']}",
                    ],
                    root,
                )
            )
        steps.append(
            Step(
                "build",
                [
                    sys.executable,
                    str(Path(__file__).with_name("build_closure.py")),
                    str(tree),
                    "--config",
                    "Debug",
                    "--closures",
                    *TEST_HOST_CLOSURES,
                    "--targets",
                    *DSP_DIFF_TARGETS,
                ],
                root,
            )
        )
        return steps


class TestArm(Product):
    """dsp-diff's ARM programs, from the ARM test tree configured as the unit-arm gate configures it."""

    def steps(self, root: Path) -> list[Step]:
        tree = root / TEST_ARM_TREE
        steps = []
        # The tree's toolchain file takes DELUGE_LLVM_ROOT's clang++ as host_compilers does.
        if needs_configure(
            tree, root / "tests/trees/arm", llvm_root.host_compilers()["CXX"]
        ):
            steps.append(
                configure_step(
                    tree,
                    root / "tests/trees/arm",
                    llvm_root.host_compilers()["CXX"],
                    ["cmake", "-S", "tests/trees/arm", "-B", str(tree), "-G", "Ninja"],
                    root,
                )
            )
        steps.append(
            Step(
                "build",
                [
                    sys.executable,
                    str(Path(__file__).with_name("build_closure.py")),
                    str(tree),
                    "--targets",
                    *DSP_DIFF_TARGETS,
                ],
                root,
            )
        )
        return steps


class HostAppArm(Product):
    """The host app cross-built for arm-linux (Cortex-A9, NEON) with clang, for the ARM golden_vt_render."""

    def steps(self, root: Path) -> list[Step]:
        tree = root / HOST_APP_ARM_TREE
        steps = []
        # The toolchain file takes DELUGE_LLVM_ROOT's clang++ as host_compilers does.
        if needs_configure(
            tree, root / "src/platform/host", llvm_root.host_compilers()["CXX"]
        ):
            steps.append(
                configure_step(
                    tree,
                    root / "src/platform/host",
                    llvm_root.host_compilers()["CXX"],
                    [
                        "cmake",
                        "-S",
                        "src/platform/host",
                        "-B",
                        str(tree),
                        "-G",
                        "Ninja",
                        f"-DCMAKE_TOOLCHAIN_FILE={root / 'src/platform/host/arm-linux-toolchain.cmake'}",
                    ],
                    root,
                )
            )
        steps.append(Step("build", ninja_build(tree), root))
        return steps


LOG_ROUND_TRIP_ARM_TREE = Path("build") / "log-round-trip-arm"


class LogRoundTripArm(Product):
    """The log round trip's device half: the fixture with device-form records, cross-built for arm-linux."""

    def steps(self, root: Path) -> list[Step]:
        tree = root / LOG_ROUND_TRIP_ARM_TREE
        source = root / "tests/component/log-round-trip/arm"
        steps = []
        if needs_configure(tree, source, llvm_root.host_compilers()["CXX"]):
            steps.append(
                configure_step(
                    tree,
                    source,
                    llvm_root.host_compilers()["CXX"],
                    [
                        "cmake",
                        "-S",
                        str(source),
                        "-B",
                        str(tree),
                        "-G",
                        "Ninja",
                        f"-DCMAKE_TOOLCHAIN_FILE={root / 'cmake/arm-linux-clang.cmake'}",
                    ],
                    root,
                )
            )
        steps.append(
            Step(
                "build",
                tree_build(tree, ["ninja", "-C", str(tree), "log_round_trip_device"]),
                root,
            )
        )
        return steps


class GoldenVtRenderArm(Product):
    """golden_vt_render for armv7 Linux, linked against the arm-linux host app, run under qemu."""

    def outputs(self, root: Path) -> list[Path]:
        return [
            root
            / SHARED_TARGET_SUBDIR
            / ARM_TARGET
            / HARNESS_PROFILE
            / "golden_vt_render"
        ]

    def steps(self, root: Path) -> list[Step]:
        return [
            Step(
                "build",
                [*GOLDEN_CARGO_BUILD, "--target", ARM_TARGET],
                root,
                {
                    "DELUGE_HOSTAPP_BUILD_DIR": str(root / HOST_APP_ARM_TREE),
                    # The GCC cross driver only links: the objects are clang's.
                    "CARGO_TARGET_ARMV7_UNKNOWN_LINUX_GNUEABIHF_LINKER": "arm-linux-gnueabihf-gcc",
                    "CFLAGS_armv7_unknown_linux_gnueabihf": ARM_CPU_FLAGS,
                    "CXXFLAGS_armv7_unknown_linux_gnueabihf": ARM_CPU_FLAGS,
                },
            )
        ]


class GoldenVtRender(Product):
    def outputs(self, root: Path) -> list[Path]:
        return [root / SHARED_TARGET_SUBDIR / HARNESS_PROFILE / "golden_vt_render"]

    def steps(self, root: Path) -> list[Step]:
        return [
            Step(
                "build",
                GOLDEN_CARGO_BUILD,
                root,
                {"DELUGE_HOSTAPP_BUILD_DIR": str(root / HOST_APP_TREE)},
            )
        ]


class GoldenVtRenderAsan(Product):
    """golden_vt_render linked against the AddressSanitizer host app, with the allocator's heap poisoning on."""

    def outputs(self, root: Path) -> list[Path]:
        return [root / ASAN_TARGET_SUBDIR / HARNESS_PROFILE / "golden_vt_render"]

    def steps(self, root: Path) -> list[Step]:
        return [
            Step(
                "build",
                [*GOLDEN_CARGO_BUILD, "--features", "asan"],
                root,
                {
                    "DELUGE_HOSTAPP_BUILD_DIR": str(root / HOST_APP_ASAN_TREE),
                    "CARGO_TARGET_DIR": str(root / ASAN_TARGET_SUBDIR),
                    # clang links, so -fsanitize=address takes clang's runtime, the one the objects were built for.
                    "CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER": llvm_root.host_compilers()[
                        "CC"
                    ],
                },
            )
        ]


class GoldenVtRenderCov(Product):
    """golden_vt_render linked against the coverage host app, with the profile runtime its objects call."""

    def outputs(self, root: Path) -> list[Path]:
        return [root / COVERAGE_TARGET / HARNESS_PROFILE / "golden_vt_render"]

    def steps(self, root: Path) -> list[Step]:
        return [
            Step(
                "build",
                [*GOLDEN_CARGO_BUILD, "--features", "coverage"],
                root,
                {
                    "DELUGE_HOSTAPP_BUILD_DIR": str(root / COVERAGE_TREE),
                    "CARGO_TARGET_DIR": str(root / COVERAGE_TARGET),
                    # clang links, so -fprofile-instr-generate takes the profile runtime of the clang that compiled.
                    "CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER": llvm_root.host_compilers()[
                        "CC"
                    ],
                    # Anything instrumented a build script runs profiles here, not into the source tree.
                    "LLVM_PROFILE_FILE": str(
                        root / COVERAGE_TREE.parent / "build-scripts" / "%p.profraw"
                    ),
                },
            )
        ]


def run_steps(
    product: Product, root: Path, env: dict[str, str], log=None
) -> str | None:
    """Run `product`'s steps in `env` (each step's own environment over it), output to `log` (None: inherited); why
    it failed, or None."""
    for step in product.steps(root):
        print(
            f"==> build {product.name}: {step.what}: {' '.join(step.argv)}", flush=True
        )
        result = subprocess.run(
            step.argv,
            cwd=step.cwd,
            env=dict(env, **step.env),
            check=False,
            stdout=log,
            stderr=subprocess.STDOUT if log is not None else None,
        )
        if result.returncode != 0:
            return f"failed to build ({step.what}, exit {result.returncode})"
    return None


def prebuilt_outputs(
    names: list[str], known: dict[str, Product], root: Path
) -> list[Path]:
    """The outputs of the products `names` (not their dependencies), for running them prebuilt."""
    outputs: list[Path] = []
    for name in dict.fromkeys(names):
        found = known[name].outputs(root)
        if not found:
            raise ValueError(f"build product '{name}' has no prebuilt outputs")
        outputs += found
    return outputs


def products(root: Path) -> dict[str, Product]:
    host_app_env = {
        "DELUGE_HOSTAPP_BUILD_DIR": str(root / HOST_APP_TREE),
        # The gate scripts' name for the same tree.
        "BUILD_DIR": str(root / HOST_APP_TREE),
    }
    return {
        "host-app": HostApp("host-app", [], ["cmake", "clang"], host_app_env),
        "test-host": TestHost(
            "test-host",
            [],
            ["cmake", "clang"],
            {
                "DELUGE_CPP_TREE": str(root / TEST_HOST_TREE),
                "DELUGE_CPP_CONFIG": "Debug",
                "CARGO_TARGET_DIR": str(root / CPP_TARGET_SUBDIR),
            },
        ),
        "test-arm": TestArm(
            "test-arm", [], ["cmake", "clang", "arm-linux-gnueabihf-gcc"], {}
        ),
        "host-app-arm": HostAppArm(
            "host-app-arm", [], ["cmake", "clang", "arm-linux-gnueabihf-gcc"], {}
        ),
        "log-round-trip-arm": LogRoundTripArm(
            "log-round-trip-arm", [], ["cmake", "clang", "arm-linux-gnueabihf-gcc"], {}
        ),
        "golden-vt-render-arm": GoldenVtRenderArm(
            "golden-vt-render-arm",
            ["host-app-arm"],
            ["cargo", "qemu-arm"],
            {
                "GOLDEN_VT_RENDER_TARGET": ARM_TARGET,
                "GOLDEN_VT_RENDER_WRAPPER": "qemu-arm -L /usr/arm-linux-gnueabihf -cpu cortex-a9",
            },
        ),
        "golden-vt-render": GoldenVtRender(
            "golden-vt-render",
            ["host-app"],
            ["cargo"],
            host_app_env,
        ),
        "host-app-asan": HostAppAsan(
            "host-app-asan",
            [],
            ["cmake", "clang-asan"],
            {"DELUGE_HOSTAPP_BUILD_DIR": str(root / HOST_APP_ASAN_TREE)},
        ),
        "host-app-cov": HostAppCov(
            "host-app-cov",
            [],
            ["cmake", "clang"],
            {"DELUGE_HOSTAPP_BUILD_DIR": str(root / COVERAGE_TREE)},
        ),
        "golden-vt-render-cov": GoldenVtRenderCov(
            "golden-vt-render-cov",
            ["host-app-cov"],
            ["cargo"],
            {
                "DELUGE_HOSTAPP_BUILD_DIR": str(root / COVERAGE_TREE),
                "CARGO_TARGET_DIR": str(root / COVERAGE_TARGET),
                "BUILD_DIR": str(root / COVERAGE_TREE),
            },
        ),
        "golden-vt-render-asan": GoldenVtRenderAsan(
            "golden-vt-render-asan",
            ["host-app-asan"],
            ["cargo", "clang-asan"],
            {
                "DELUGE_HOSTAPP_BUILD_DIR": str(root / HOST_APP_ASAN_TREE),
                "CARGO_TARGET_DIR": str(root / ASAN_TARGET_SUBDIR),
                "BUILD_DIR": str(root / HOST_APP_ASAN_TREE),
            },
        ),
    }


def order(wanted: list[str], known: dict[str, Product]) -> list[str]:
    """`wanted` and everything they depend on, each once, dependencies first."""
    ordered: list[str] = []

    def visit(name: str, path: tuple[str, ...]) -> None:
        if name in ordered:
            return
        if name in path:
            raise ValueError(
                f"build products depend on each other in a cycle: {' -> '.join((*path, name))}"
            )
        for dep in known[name].deps:
            visit(dep, (*path, name))
        ordered.append(name)

    for name in wanted:
        visit(name, ())
    return ordered


__all__ = [
    "CPP_TARGET_SUBDIR",
    "GOLDEN_CARGO_BUILD",
    "HARNESS_PROFILE",
    "HOST_APP_TREE",
    "SHARED_TARGET_SUBDIR",
    "TREE_BUILD_LOCK",
    "Product",
    "Step",
    "clear_tree",
    "configure_step",
    "needs_configure",
    "order",
    "products",
    "run_steps",
    "test_compilers",
    "tree_build",
    "tree_cxx",
    "tree_hold",
]


def main(argv: list[str]) -> int:
    """`test_builds.py build <product>...`: build the products named and their dependencies, as ./dbt test does, for
    the scripts that run a product outside the runner (source_coverage.sh)."""
    if len(argv) < 2 or argv[0] != "build":
        print("usage: test_builds.py build <product>...", file=sys.stderr)
        return 2
    root = Path(__file__).resolve().parents[2]
    known = products(root)
    if unknown := [n for n in argv[1:] if n not in known]:
        print(
            f"test_builds.py: unknown product(s) {', '.join(unknown)}", file=sys.stderr
        )
        return 2
    env = {**llvm_root.host_compilers(), **os.environ}
    for name in order(argv[1:], known):
        if why := run_steps(known[name], root, env):
            print(f"test_builds.py: {name} {why}", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
