#! /usr/bin/env python3
"""Build the firmware: C++ app under clang/ThinLTO, linked by the Rust BSP via lld.

Two steps:

  1. cmake builds the C++ app objects with clang, in `build/`. Under Release these are LLVM
     bitcode, not ELF.
  2. cargo archives them and links the Rust firmware with lld, running LTO across the Rust/C++
     boundary.

cargo does not track the C++ sources, so step 1 runs every time; editing a .cpp and running only
cargo would link stale objects.

NOTE: CMake produces only library targets — there is no standalone C++-only `deluge` executable
target to build against.
"""

import argparse
import importlib
import os
import shutil
import subprocess
import sys
from collections.abc import Mapping, Sequence
from pathlib import Path

import build_identity
import llvm_root
import memory_routines
import stage_uf2
import util
import zero_sections

# The C++ targets the Rust build script archives + links (mirrors its panic message).
CPP_TARGETS = [
    "deluge_app",
    "eyalroz_printf",
    "deluge_platform_mem",
    "deluge_dsp_fixed",
    "deluge_dsp_float",
    "deluge_instruments_float",
    "deluge_synth",
    "deluge_base",
    "deluge_base_modules",
    "deluge_serialization",
    "deluge_music",
    "deluge_midi",
    "deluge_control",
    "deluge_project",
    "deluge_ui_controls",
    "deluge_instruments_classic",
    "deluge_effects",
    "deluge_host_chains",
    "deluge_ui_gfx_oled",
    "deluge_ui_gfx_grid",
    "deluge_ui_widgets_core",
    "deluge_ui_widgets_oled",
    "deluge_ui_widgets_grid",
    "deluge_ui_views_oled",
    "deluge_ui_views_grid",
    "deluge_ui_shell",
    "deluge_base_notify",
    "deluge_ui_scenes",
    "deluge_ui_scenes_bind",
    "deluge_l10n",
]

RUST_BSP_DIR = Path("src/platform/device")
# The device crate, selected from the root workspace.
RUST_PACKAGE = "deluge_platform_device"
BUILD_DIR = "build"
# Feature set matching clang's, so LLVM will inline across the language boundary.
RUST_TARGET = str(RUST_BSP_DIR / "armv7a-deluge-eabihf.json")
MULTILIB = "thumb/v7-a+simd/hard"

BUILD_CONFIGS = {
    "release": "Release",
    "relwithdebinfo": "RelWithDebInfo",
    "debug": "Debug",
}

# Cargo profile per CMake config. RelWithDebInfo ships the optimised Rust half:
# it is the device dev build (-O2 + ThinLTO, and ENABLE_TEXT_OUTPUT is defined
# for it, so D_PRINTLN survives — see src/deluge/CMakeLists.txt).
CARGO_RELEASE_CONFIGS = {"Release", "RelWithDebInfo"}


def argparser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="build",
        description="Build the firmware (clang/ThinLTO C++ + Rust BSP, linked by lld)",
    )
    parser.group = "Building"
    parser.add_argument(
        "-v", "--verbose", help="Verbose cmake + cargo output", action="store_true"
    )
    parser.add_argument(
        "-c",
        "--clean-first",
        help="Clean the C++ app objects before rebuilding",
        action="store_true",
    )
    parser.add_argument(
        "config",
        nargs="?",
        default="release",
        choices=list(BUILD_CONFIGS.keys()) + list(BUILD_CONFIGS.values()),
        help=(
            "Build configuration (default: release). release = shipping image, "
            "no D_PRINTLN output. relwithdebinfo = device dev build, same -O2 "
            "plus debug logging. debug = -Og plus debug logging; whether that is "
            "fast enough for glitch-free audio on hardware is UNMEASURED (see "
            "DELUGE_DEBUG_OPT_LEVEL in the root CMakeLists)."
        ),
    )
    parser.add_argument(
        "--clippy",
        help="Lint the Rust BSP for the device (cargo clippy -D warnings) instead of linking the firmware",
        action="store_true",
    )
    # Anything unrecognised is forwarded to `cargo build` (e.g. --features).
    return parser


def toolchain_dir(root: Path) -> Path:
    """The toolchain's `current` directory: DBT_TOOLCHAIN_PATH's when set (a worktree shares its clone's toolchain,
    as ./dbt does), else the tree's own."""
    return Path(os.environ.get("DBT_TOOLCHAIN_PATH") or root) / "toolchain/current"


def atfe_bin(root: Path) -> Path:
    """The toolchain's LLVM tools (Arm Toolchain for Embedded): the device build's, unless DELUGE_LLVM_ROOT replaces
    them, and always the ones that read the finished image."""
    return toolchain_dir(root) / "atfe/bin"


def toolchain_remap_flags(root: Path) -> list[str]:
    """The `-fmacro-prefix-map` for a toolchain kept outside the repo (DBT_TOOLCHAIN_PATH), else nothing."""
    tc_root = toolchain_dir(root).parent.parent
    if tc_root.resolve().is_relative_to(root.resolve()):
        return []
    return [f"-fmacro-prefix-map={tc_root}/=toolchain/"]


def path_remap_flags(root: Path) -> list[str]:
    """rustc flags that keep the build machine's paths out of the image.

    Panic locations (`core::panic::Location`, `file!()`) are embedded in the
    loaded .rodata. Remapping only the `macro` scope makes them repo-relative
    while the ELF's DWARF keeps absolute paths, so debuggers, addr2line and the
    trace tools still find sources. rustc applies the LAST matching prefix, so
    the repo root comes first and the more specific out-of-tree prefixes (a
    CARGO_HOME or sysroot outside the repo, as in CI) after it.
    """
    sysroot = subprocess.run(
        ["rustc", "--print", "sysroot"],
        cwd=root,
        env=os.environ,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    flags = ["--remap-path-scope=macro", f"--remap-path-prefix={root}/="]
    # Inside the repo the root prefix already makes these repo-relative.
    cargo_home = os.environ.get("CARGO_HOME")
    if cargo_home and not Path(cargo_home).is_relative_to(root):
        flags.append(f"--remap-path-prefix={cargo_home}/=cargo/")
    if not Path(sysroot).is_relative_to(root):
        flags.append(f"--remap-path-prefix={sysroot}/=rust/")
    return flags


def gnu_runtime_flags(root: Path) -> tuple[list[str], list[str], list[str]]:
    """The compile, C++ include and link flags that take the runtimes from the toolchain's GCC sysroot: newlib, libstdc++ and
    libgcc, from the hard-float NEON multilib."""
    gcc = toolchain_dir(root) / "arm-none-eabi-gcc"
    sysroot = gcc / "arm-none-eabi"
    # The GCC version dir moves with toolchain bumps; discover it.
    cxx_inc = sorted((sysroot / "include/c++").glob("*"))
    if not cxx_inc:
        raise SystemExit(f"no libstdc++ headers under {sysroot / 'include/c++'}")
    gcc_lib = sorted((gcc / "lib/gcc/arm-none-eabi").glob("*"))
    if not gcc_lib:
        raise SystemExit(f"no libgcc under {gcc / 'lib/gcc/arm-none-eabi'}")
    compile_flags = [
        "-stdlib=libstdc++",
        f"--sysroot={sysroot}",
        f"--gcc-toolchain={gcc}",
    ]
    # bits/c++config.h is per-multilib, and the fallback copy is soft-float.
    include_flags = [f"-isystem{cxx_inc[0]}/arm-none-eabi/{MULTILIB}"]
    link_flags = [
        f"--sysroot={sysroot}",
        f"--gcc-toolchain={gcc}",
        "-stdlib=libstdc++",
        # libgcc, and unwindlib=none because a bare-metal GCC sysroot has no
        # libgcc_eh: the unwinder lives inside libgcc.a itself.
        "--rtlib=libgcc",
        "--unwindlib=none",
        # Clang does not implement GCC multilib selection for Arm, so the
        # hard-float NEON multilib is named explicitly. Getting this wrong is
        # the std::lround()-returns-0 failure.
        f"-L{sysroot}/lib/{MULTILIB}",
        f"-L{gcc_lib[0]}/{MULTILIB}",
    ]
    return compile_flags, include_flags, link_flags


def llvm_runtime_flags(root: Path) -> tuple[list[str], list[str], list[str]]:
    """The compile, C++ include and link flags that take the runtimes from the toolchain's llvm-runtimes/: picolibc, compiler-rt's
    builtins, libunwind, libc++abi and libc++, built for exactly these target flags and installed flat."""
    sysroot = toolchain_dir(root) / "llvm-runtimes"
    if not (sysroot / "include/c++/v1").is_dir():
        raise SystemExit(
            f"no libc++ headers under {sysroot}: the toolchain predates the LLVM runtimes"
        )
    compile_flags = ["-stdlib=libc++", f"--sysroot={sysroot}"]
    link_flags = [f"--sysroot={sysroot}", f"-L{sysroot}/lib"]
    return compile_flags, [], link_flags


def device_cxx_env(root: Path, config: str, runtimes: str) -> dict[str, str]:
    """Env for the pieces of the build that shell out to a C++ compiler themselves.

    sample_convert's build.rs compiles a device shim directly rather than through
    cmake, so it needs the same compiler and flags — a GCC-built shim would not
    link against a clang-built app (see the int32_t mangling note above).
    """
    if runtimes == "llvm":
        runtime_compile, runtime_include, runtime_link = llvm_runtime_flags(root)
    else:
        runtime_compile, runtime_include, runtime_link = gnu_runtime_flags(root)

    flags = [
        "--target=armv7a-none-eabihf",
        "-mcpu=cortex-a9",
        # neon-fp16, not neon: -mfpu=neon DISABLES fp16, which rustc leaves on by
        # the cortex-a9 default, and that mismatch blocks cross-language inlining.
        "-mfpu=neon-fp16",
        "-mfloat-abi=hard",
        "-mthumb",
        "-mlittle-endian",
        # The app's ARCH_FLAGS carry it, and the runtimes are built with it: the shim must not access memory
        # unaligned either.
        "-mno-unaligned-access",
        *runtime_compile,
        # __FILE__ names repo-relative paths, as the app's own objects do (CMakeLists.txt).
        f"-fmacro-prefix-map={root}/=",
        *toolchain_remap_flags(root),
        *runtime_include,
    ]
    # Absolute paths, not bare names: the build scripts check is_file() on these. Resolved as the toolchain file
    # resolves clang (DELUGE_LLVM_ROOT, else the toolchain's), so the link uses the compiler that built the objects.
    clangxx = llvm_root.llvm_tool("clang++", atfe_bin(root))
    # The archiver must read the compiler's bitcode to index it: one that cannot writes an archive whose symbol
    # index is empty for every member, and the linker then pulls in none of them.
    llvm_ar = llvm_root.llvm_tool("llvm-ar", atfe_bin(root))

    # The clang/lld device link's flags, emitted here rather than hardcoded in
    # .cargo/config.toml, because the toolchain/sysroot paths are per-checkout
    # (derived from the repo root, not one developer's absolute paths).
    # A per-target RUSTFLAGS env var REPLACES the config's rustflags array, so
    # this list must be complete. The libraries themselves are device.rs's.
    link_args = [
        "--target=armv7a-none-eabihf",
        "-mcpu=cortex-a9",
        # neon-fp16, not neon: clang's -mfpu=neon DISABLES fp16, which rustc
        # leaves on by the cortex-a9 default, and that one callee-only feature
        # mismatch blocks every cross-language inline.
        "-mfpu=neon-fp16",
        "-mfloat-abi=hard",
        "-nostartfiles",
        "-fuse-ld=lld",
        "-flto=thin",
        *runtime_link,
        # The app's inline threshold (the root CMakeLists.txt's Inlining note), at the ThinLTO link, where most of
        # the app's inlining happens
        "-Wl,-mllvm,-inline-threshold=5",
        # The C++ half's ThinLTO modules come from a cache the links share.
        f"-Wl,--thinlto-cache-dir={root / 'target' / Path(RUST_TARGET).stem / 'thinlto-cache'}",
        "-Wl,--thinlto-cache-policy=cache_size_bytes=1g",
    ]
    rustflags = ["-Clinker-plugin-lto", "-Clinker-flavor=gcc"]
    for arg in link_args:
        rustflags.append(f"-Clink-arg={arg}")
    rustflags += path_remap_flags(root)

    return {
        "DELUGE_BUILD_DIR": str(root / BUILD_DIR),
        "DELUGE_BUILD_CONFIG": config,
        "DELUGE_DEVICE_CXX": clangxx,
        "DELUGE_DEVICE_CXXFLAGS": " ".join(flags),
        "DELUGE_DEVICE_AR": llvm_ar,
        "CARGO_TARGET_ARMV7A_DELUGE_EABIHF_LINKER": clangxx,
        "CARGO_TARGET_ARMV7A_DELUGE_EABIHF_RUSTFLAGS": " ".join(rustflags),
    }


def stage_artifacts(root: Path, config: str) -> int:
    """Copy the cargo-linked ELF into build/<config>/ and derive .hex/.nmdump.

    cargo owns the real output path (the workspace's target/<triple>/<profile>/deluge-rust), but
    dbt sizediff and the VS Code launch configs expect the
    build/<Config>/deluge.* layout. Staging keeps that contract without
    teaching every consumer about cargo's directory scheme.
    """
    profile = "release" if config in CARGO_RELEASE_CONFIGS else "debug"
    triple = Path(RUST_TARGET).stem  # armv7a-deluge-eabihf
    src_elf = root / "target" / triple / profile / "deluge-rust"
    if not src_elf.is_file():
        print(f"stage: no ELF at {src_elf}", file=sys.stderr)
        return 1

    out_dir = root / BUILD_DIR / config
    out_dir.mkdir(parents=True, exist_ok=True)
    # The previous build's outputs go first: a staging that fails below must not leave them beside
    # an ELF that does not match them.
    for suffix in (".elf", ".bin", ".hex", ".nmdump", ".uf2"):
        (out_dir / f"deluge{suffix}").unlink(missing_ok=True)
    elf = out_dir / "deluge.elf"
    staging = out_dir / "deluge.elf.staging"
    shutil.copy2(src_elf, staging)

    llvm_bin = atfe_bin(root)
    objcopy = llvm_bin / "llvm-objcopy"
    nm = llvm_bin / "llvm-nm"

    try:
        zero_sections.check(staging, llvm_bin / "llvm-readelf", objcopy, nm)
    except zero_sections.ZeroSectionError as e:
        print(f"stage: {e}", file=sys.stderr)
        return 1
    try:
        memory_routines.check(staging, nm)
    except memory_routines.MemoryRoutineError as e:
        print(f"stage: {e}", file=sys.stderr)
        return 1

    staging.replace(elf)

    # Code the boot runs before it has restarted SDRAM, or the audio, streaming and interrupt tiers run, must stay in SRAM
    # (tools/check_placement.py).
    tools = {
        "objdump": llvm_bin / "llvm-objdump",
        "nm": nm,
        "objcopy": objcopy,
        "readelf": llvm_bin / "llvm-readelf",
        "cxxfilt": llvm_bin / "llvm-cxxfilt",
    }
    placement = subprocess.run(
        [
            sys.executable,
            str(root / "tools/check_placement.py"),
            str(elf),
            *(f"--{k}={v}" for k, v in tools.items()),
            *(["--bench-image"] if bench_tree(root / BUILD_DIR) else []),
        ],
        check=False,
    )
    if placement.returncode != 0:
        print(
            f"stage: the placement check failed (exit {placement.returncode})",
            file=sys.stderr,
        )
        return 1

    # No flat .bin: the image spans SDRAM and SRAM. Its installable form is the .uf2.
    result = util.run(
        [str(objcopy), "-O", "ihex", "-S", str(elf), str(out_dir / "deluge.hex")]
    )
    if result != 0:
        return result

    with open(out_dir / "deluge.nmdump", "w") as f:
        result = subprocess.run(
            [
                str(nm),
                "-t",
                "d",
                "-S",
                "-C",
                "-r",
                "--special-syms",
                "--size-sort",
                str(elf),
            ],
            stdout=f,
            check=False,
        ).returncode
        if result != 0:
            return result

    # The installable form: a DAPP image the app-loader places, as USB UPDATE takes it.
    result = stage_uf2.stage(root, sdk_config_args(root), elf, out_dir / "deluge.uf2")
    if result != 0:
        print("stage: the .uf2 could not be written", file=sys.stderr)
        return result

    print(f"Staged {elf.relative_to(root)} (+ .hex/.uf2/.nmdump)")
    return 0


def bench_tree(build_dir: Path) -> bool:
    """Whether the C++ tree at @p build_dir was configured with DELUGE_DSP_BENCH: its image runs the bench at boot and
    starts no app tier (the device crate reads the same cache entry for `cfg(dsp_bench)`)."""
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        return False
    for line in cache.read_text().splitlines():
        if line.startswith("DELUGE_DSP_BENCH:"):
            return line.split("=", 1)[-1].strip().upper() in {
                "1",
                "ON",
                "YES",
                "TRUE",
                "Y",
            }
    return False


def runtimes_mismatch(configured: str, env: Mapping[str, str]) -> str | None:
    """Why the build must stop when the environment's DELUGE_RUNTIMES disagrees with the tree's; None when it agrees
    or is unset. The C++ objects are compiled against one set of runtime headers at configure, so the link must take
    the same libraries."""
    wanted = env.get("DELUGE_RUNTIMES")
    if not wanted or wanted == configured:
        return None
    return (
        f"DELUGE_RUNTIMES={wanted}, but this tree is configured for {configured}; "
        f"./dbt configure -f --runtimes {wanted}"
    )


def check_tree_is_clang(build_dir: str) -> int:
    """Fail loudly if an existing build_dir was configured with a non-clang compiler.

    A build/ configured with GCC (by hand, or by an older checkout) cannot feed the
    clang link. Reusing it
    would archive GCC-mangled objects into what this build treats as the clang
    tree -- and because Debug objects are plain ELF, the link SUCCEEDS with a
    corrupt ABI instead of failing here, surfacing later as baffling
    "undefined reference to ...(long)" errors. Refuse instead of silently
    deleting the developer's tree for them.
    """
    cache = Path(build_dir) / "CMakeCache.txt"
    if not cache.is_file():
        return 0
    compiler_line = next(
        (
            line
            for line in cache.read_text().splitlines()
            if line.startswith("CMAKE_CXX_COMPILER:")
        ),
        "",
    )
    if "clang" in compiler_line:
        return 0
    print(
        f"{build_dir}/ exists but was not configured with clang "
        f"({compiler_line or 'CMAKE_CXX_COMPILER not found in CMakeCache.txt'}). "
        f"This tree must be clang's -- its objects cannot be mixed with a "
        f"GCC-configured tree. Run `rm -rf {build_dir}` and retry.",
        file=sys.stderr,
    )
    return 1


def device_feature_args(cargo_extra: list[str]) -> list[str]:
    """The device build's features: `rtt`, without the host binary's default `host-runtime`.

    A caller that passes `--no-default-features` itself is choosing the feature set, so `rtt` is left
    to it.
    """
    if "--no-default-features" in cargo_extra:
        return []
    return ["--no-default-features", "--features", "rtt"]


def sdk_config_args(root: Path) -> list[str]:
    """`cargo --config src/platform/device/local-sdk.toml` when the local deluge-sdk override exists.

    Cargo.toml pins the deluge-sdk crates to a revision so any checkout can
    build. local-sdk.toml (gitignored) patches them back to a sibling
    ../deluge-sdk working copy for live SDK development; absent it, the build
    uses exactly what the pinned revision gives everyone else.
    """
    override = RUST_BSP_DIR / "local-sdk.toml"
    return ["--config", str(override)] if (root / override).is_file() else []


def main(argv: Sequence[str] | None = None) -> int:
    (args, cargo_extra) = argparser().parse_known_args(argv)

    root = util.get_git_root()
    os.chdir(root)
    config = BUILD_CONFIGS.get(args.config, args.config)

    # ── Configure the clang tree if it isn't already ─────────────────────────
    # Via task-configure so the generator, cross-configs and compile_commands
    # export stay identical to `dbt configure` (which clang-tidy CI relies on).
    if not os.path.exists(BUILD_DIR):
        result = importlib.import_module("task-configure").main([])
        if result != 0:
            return result
    else:
        result = check_tree_is_clang(BUILD_DIR)
        if result != 0:
            return result
        mismatch = llvm_root.tree_compiler_mismatch(
            BUILD_DIR, llvm_root.llvm_tool("clang++", atfe_bin(root))
        )
        if mismatch:
            print(mismatch, file=sys.stderr)
            return 1

    runtimes = util.configured_runtimes(Path(BUILD_DIR))
    mismatch = runtimes_mismatch(runtimes, os.environ)
    if mismatch:
        print(mismatch, file=sys.stderr)
        return 1

    # ── Step 1: build the C++ app objects (bitcode under Release) ────────────
    cmake_args = [
        "cmake",
        "--build",
        BUILD_DIR,
        "--config",
        config,
        "--target",
        *CPP_TARGETS,
    ]
    if args.verbose:
        cmake_args += ["--verbose"]
    if args.clean_first:
        cmake_args += ["--clean-first"]
    else:
        os.environ["NINJA_STATUS"] = "[%s/%t %p :: %e] "
    result = util.run(cmake_args)
    if result != 0:
        return result
    # Step 1 reconfigures a tree whose CMake inputs changed, and a cache that lacked DELUGE_RUNTIMES then takes the
    # default: the link must follow what the objects were just compiled against.
    runtimes = util.configured_runtimes(Path(BUILD_DIR))
    mismatch = runtimes_mismatch(runtimes, os.environ)
    if mismatch:
        print(mismatch, file=sys.stderr)
        return 1

    # ── Step 2: archive the C++ objects + link the Rust firmware with lld ────
    # -Zbuild-std because the target is a JSON spec with no prebuilt core; the
    # spec exists to match clang's target features (see armv7a-deluge-eabihf.json).
    cargo_args = [
        "cargo",
        "clippy" if args.clippy else "build",
        "-p",
        RUST_PACKAGE,
        "--target",
        RUST_TARGET,
        "-Zbuild-std=core,alloc",
        "-Zjson-target-spec",
    ]
    if config in CARGO_RELEASE_CONFIGS:
        cargo_args += ["--release"]
    if args.verbose:
        cargo_args += ["--verbose"]
    cargo_args += device_feature_args(cargo_extra)
    cargo_args += cargo_extra
    cargo_args += sdk_config_args(root)
    if args.clippy:
        # No --no-deps: clippy lints every workspace member in the device graph (the allocator, resource and sample
        # crates) for the device target too, not only the BSP.
        cargo_args += ["--", "-D", "warnings"]

    # The commit and dirty flag, rewritten only when they change, so a build with nothing changed stays fresh.
    env = {
        **os.environ,
        **device_cxx_env(root, config, runtimes),
        **build_identity.identity_env(root, root / "build"),
        # The link libraries (device.rs) and the sample-convert shim's flags follow the tree's runtimes.
        "DELUGE_RUNTIMES": runtimes,
    }
    result = subprocess.run(cargo_args, cwd=root, env=env, check=False).returncode
    if result != 0 or args.clippy:
        return result

    return stage_artifacts(root, config)


if __name__ == "__main__":
    main()
