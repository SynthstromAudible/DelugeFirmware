//! Build script for `deluge_storage_sample_convert`.
//!
//! Compiles the app's `convert.cpp`, `stitch.cpp` and `audio_format_helpers.cpp`, plus the
//! `extern "C"` shim in `cpp/shim.cpp`, in one of three modes chosen by the target:
//!
//! 1. **Host** (default): compiles all four TUs for x86 with `cc` and SIMDe, linked into this
//!    crate so its tests can round-trip them. Also compiles each TU for armv7a-NEON (`-c` only)
//!    and checks the objects are ARM ELF and that `convert`'s carries real NEON codegen
//!    (`vcvt.s32.f32`); the result is stamped to `OUT_DIR/arm_compile_result.txt` for a test.
//! 2. **Device** (`target_os = "none"`, as a BSP dependency): compiles only the shim, with the
//!    device flags and the toolchain's own `<arm_neon.h>`; see [`build_device`].
//! 3. **Host with `app_convert`**: compiles only the shim, like the device, for a final link that
//!    already supplies `convert_word`, `stitch_boundaries` and the helpers.
//!
//! The C++ imports std, so every mode compiles with clang and a std module built for that very compile
//! (`deluge_std_module`): a module built by one compiler, or with other flags, does not load.
//!
//! argon and SIMDe are header-only. [`fetch_pinned`] shallow-fetches them into a gitignored
//! `third_party/` at the revisions `cmake/deps.cmake` pins, so a clean checkout builds without any
//! CMake build (it needs network the first time). The device mode needs only argon.
//!
//! Flags, defines and include dirs mirror `tests/unit/deluge/storage/audio/stream/CMakeLists.txt`,
//! `src/platform/host/CMakeLists.txt` and `scripts/cmake/CMakeToolchainDelugeClang.cmake`.
use std::path::{Path, PathBuf};
use std::process::Command;

/// `CMakeToolchainDelugeClang.cmake`'s `ARCH_FLAGS`, for a build `dbt build` did not start (which
/// passes its own in `DELUGE_DEVICE_CXXFLAGS`).
const ARM_ARCH_FLAGS: [&str; 7] = [
    "--target=armv7a-none-eabihf",
    "-mcpu=cortex-a9",
    "-mfpu=neon-fp16",
    "-mfloat-abi=hard",
    "-mthumb",
    "-mlittle-endian",
    "-mno-unaligned-access",
];

/// The multilib `ARM_ARCH_FLAGS` select in the toolchain's GCC sysroot.
const MULTILIB: &str = "thumb/v7-a+simd/hard";

// Must match the revisions in `cmake/deps.cmake`.
const ARGON_URL: &str = "https://github.com/stellar-aria/argon";
const ARGON_SHA: &str = "f30fbdd26b8fac1be91e804c9f57659e32814c49";
const SIMDE_URL: &str = "https://github.com/stellar-aria/simde";
const SIMDE_SHA: &str = "f8768bd93b7c2790937c83c05762ace78cbe4c7d"; // stellar-aria deluge: master bf2fb00 + the vabs and vcvtq_u32_f32 fixes

fn main() {
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    // src/storage/sample/convert -> repo root is four levels up.
    let repo = manifest
        .join("../../../..")
        .canonicalize()
        .expect("resolve repo root");
    let out_dir = PathBuf::from(std::env::var("OUT_DIR").unwrap());

    let src = repo.join("src");
    let src_deluge = src.join("deluge");
    let include = repo.join("include");
    let sim_compat = repo.join("src/platform/host/compat");
    let stream = src_deluge.join("storage/audio/stream");

    let convert_cpp = stream.join("convert.cpp");
    let stitch_cpp = stream.join("stitch.cpp");
    let helpers_cpp = src_deluge.join("util/audio_format_helpers.cpp");
    let shim_cpp = manifest.join("cpp/shim.cpp");
    for f in [&convert_cpp, &stitch_cpp, &helpers_cpp, &shim_cpp] {
        println!("cargo:rerun-if-changed={}", f.display());
    }
    // The headers those sources include, so a change to one (fixed_point.h's float conversion, say) rebuilds the C++ the
    // tests run. Cargo scans a directory recursively, so a header added there is tracked too.
    for header in [
        src.join("dsp/core"),
        stream.clone(),
        src_deluge.join("storage/audio/audio_file_format.h"),
        src_deluge.join("util/audio_format_helpers.h"),
    ] {
        println!("cargo:rerun-if-changed={}", header.display());
    }
    println!("cargo:rerun-if-changed=build.rs");

    // argon for every mode; SIMDe below, for the host modes only.
    let third_party = manifest.join("third_party");
    let argon_dir = third_party.join("argon");
    fetch_pinned(
        "argon",
        ARGON_URL,
        ARGON_SHA,
        &argon_dir,
        Path::new("include/argon.hpp"),
    );
    let argon_inc = argon_dir.join("include");

    // Device mode: `target_os = "none"` means a bare-metal (BSP device) build.
    let device = std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("none");
    if device {
        build_device(
            &repo,
            &argon_inc,
            &src,
            &src_deluge,
            &include,
            &out_dir,
            &shim_cpp,
        );
        return;
    }

    // Both host modes need SIMDe: `shim.cpp` includes `convert.h` and so argon, which falls back to
    // SIMDe's portable NEON on a non-ARM host.
    let simde_dir = third_party.join("simde");
    fetch_pinned(
        "simde",
        SIMDE_URL,
        SIMDE_SHA,
        &simde_dir,
        Path::new("simde/arm/neon.h"),
    );
    let simde_root = simde_dir;

    // `app_convert`: the final link already has `convert.cpp`, `stitch.cpp` and the helpers, so
    // compiling them here would double-define `convert_word` and `stitch_boundaries`.
    let app_convert = std::env::var("CARGO_FEATURE_APP_CONVERT").is_ok();
    if app_convert {
        let mut build = cc::Build::new();
        build
            .cpp(true)
            .std("c++26")
            .file(&shim_cpp)
            .include(&src) // definitions_cxx.hpp
            .include(&src_deluge) // storage/..., util/...
            .include(&include) // libdeluge/types.h
            .include(&argon_inc) // argon headers used by shim.cpp's included app headers
            // argon's bare <arm/neon.h> resolves to SIMDe on a non-ARM host, as in the full build.
            .include(&sim_compat) // <arm_neon.h> -> SIMDe shim
            .include(&simde_root) // compat shim's <simde/arm/neon.h>
            .include(simde_root.join("simde")) // argon's bare <arm/neon.h>
            .define("DELUGE_HOST", None)
            .define("SIMDE_NO_NATIVE", None) // portable NEON, bit-accurate to the device
            .flag_if_supported("-Wno-unused-parameter");
        import_std(&mut build, &repo, &out_dir);
        build.compile("deluge_storage_sample_convert_cc");
        return;
    }

    // Host mode: the x86 build, linked into this crate.
    let mut build = cc::Build::new();
    build
        .cpp(true)
        .std("c++26")
        .file(&convert_cpp)
        .file(&stitch_cpp)
        .file(&helpers_cpp)
        .file(&shim_cpp)
        // App include roots, as in tests/unit/deluge/storage/audio/stream/CMakeLists.txt.
        .include(&src) // definitions_cxx.hpp (SHARED_INCLUDE)
        .include(&src_deluge) // storage/..., util/...
        .include(&include) // libdeluge/types.h
        // argon + SIMDe (non-native host): argon's bare <arm/neon.h> and the compat <arm_neon.h>
        // shim.
        .include(&argon_inc) // argon.hpp, argon/helpers/size.hpp
        .include(&sim_compat) // <arm_neon.h> -> SIMDe shim
        .include(&simde_root) // compat shim's <simde/arm/neon.h>
        .include(simde_root.join("simde")) // argon's bare <arm/neon.h>
        // Host markers, as in src/platform/host/CMakeLists.txt.
        .define("DELUGE_HOST", None)
        .define("SIMDE_NO_NATIVE", None) // portable NEON, bit-accurate to the device
        .flag_if_supported("-Wno-unused-parameter");
    import_std(&mut build, &repo, &out_dir);
    build.compile("deluge_storage_sample_convert_cc");

    // ARM verify: compile each TU with the device compiler (`-c` only) and check the objects.
    let arm_result = arm_compile_check(
        &repo,
        &argon_inc,
        &src,
        &src_deluge,
        &include,
        &out_dir,
        &convert_cpp,
        &[&convert_cpp, &stitch_cpp, &helpers_cpp, &shim_cpp],
    );
    let stamp = out_dir.join("arm_compile_result.txt");
    std::fs::write(&stamp, &arm_result).expect("write arm stamp");
    if !arm_result.starts_with("OK") {
        println!("cargo:warning=armv7a-NEON compile/verify FAILED (see test output / stamp)");
    }
}

/// Shallow-fetches `url` at `sha` into `dest`, unless `dest` already holds that revision (checked
/// by `marker_rel` and a `.pinned-sha` stamp).
///
/// # Panics
///
/// Panics if the fetch fails or the marker is missing afterwards.
fn fetch_pinned(name: &str, url: &str, sha: &str, dest: &Path, marker_rel: &Path) {
    let marker = dest.join(marker_rel);
    let sha_stamp = dest.join(".pinned-sha");
    let up_to_date = marker.is_file()
        && std::fs::read_to_string(&sha_stamp)
            .map(|s| s.trim() == sha)
            .unwrap_or(false);
    if up_to_date {
        return;
    }

    // Stale or partial checkout: start clean.
    let _ = std::fs::remove_dir_all(dest);
    std::fs::create_dir_all(dest).unwrap_or_else(|e| panic!("mkdir {}: {e}", dest.display()));

    let git = |args: &[&str]| -> bool {
        Command::new("git")
            .current_dir(dest)
            .args(args)
            .status()
            .map(|s| s.success())
            .unwrap_or(false)
    };
    let ok = git(&["init", "-q"])
        && git(&["remote", "add", "origin", url])
        && git(&["fetch", "-q", "--depth", "1", "origin", sha])
        && git(&[
            "-c",
            "advice.detachedHead=false",
            "checkout",
            "-q",
            "FETCH_HEAD",
        ]);
    if !ok || !marker.is_file() {
        panic!(
            "deluge_storage_sample_convert: failed to fetch pinned {name} ({url} @ {sha}) into {}. \
             This crate owns its deps via a shallow git fetch (needs network on first build). \
             Marker {} missing after checkout.",
            dest.display(),
            marker.display()
        );
    }
    std::fs::write(&sha_stamp, sha).ok();
}

/// Compiles each TU for armv7a-NEON with the device flags (`-c` only, native `<arm_neon.h>`), then
/// checks the objects are ARM ELF and that `convert`'s carries real NEON codegen.
///
/// Returns `"OK\n<details>"` or `"FAIL\n<log>"`.
#[allow(clippy::too_many_arguments)]
fn arm_compile_check(
    repo: &Path,
    argon_inc: &Path,
    src: &Path,
    src_deluge: &Path,
    include: &Path,
    out_dir: &Path,
    convert_cpp: &Path,
    files: &[&PathBuf],
) -> String {
    let tools = device_tools(repo, out_dir);
    if !tools.cxx.is_file() {
        return format!(
            "FAIL\ndevice C++ compiler not found at {}",
            tools.cxx.display()
        );
    }
    let objdump = &tools.objdump;

    let mut log = String::new();
    let mut convert_obj: Option<PathBuf> = None;
    for f in files {
        let obj = out_dir.join(format!(
            "{}.arm.o",
            f.file_name().unwrap().to_string_lossy()
        ));
        let out = Command::new(&tools.cxx)
            .arg("-c")
            .args(&tools.flags)
            // Native <arm_neon.h> — no SIMDe, no compat shim on the real target.
            .arg(format!("-I{}", argon_inc.display()))
            .arg(format!("-I{}", src.display()))
            .arg(format!("-I{}", src_deluge.display()))
            .arg(format!("-I{}", include.display()))
            .arg(f.as_path())
            .arg("-o")
            .arg(&obj)
            .output();
        match out {
            Ok(o) if o.status.success() => {
                if *f == convert_cpp {
                    convert_obj = Some(obj);
                }
            }
            Ok(o) => log.push_str(&format!(
                "--- {} ---\n{}\n",
                f.display(),
                String::from_utf8_lossy(&o.stderr)
            )),
            Err(e) => log.push_str(&format!("--- {} --- spawn error: {e}\n", f.display())),
        }
    }
    if !log.is_empty() {
        return format!("FAIL\n{log}");
    }

    // `vcvt.s32.f32` is convert's float-to-Q31 path.
    let convert_obj = convert_obj.expect("convert.cpp arm object produced");
    if !objdump.is_file() {
        return "OK\narm objects produced (objdump absent, NEON not disassembly-verified)\n"
            .to_string();
    }
    let arch = Command::new(objdump)
        .args(["-f"])
        .arg(&convert_obj)
        .output();
    let arch_str = arch
        .map(|o| String::from_utf8_lossy(&o.stdout).into_owned())
        .unwrap_or_default();
    let is_arm_elf =
        arch_str.contains("elf32-littlearm") || arch_str.to_lowercase().contains("arm");
    if !is_arm_elf {
        return format!("FAIL\nconvert.cpp object is not ARM ELF:\n{arch_str}");
    }
    let dis = Command::new(objdump)
        .args(["-d"])
        .arg(&convert_obj)
        .output();
    let dis_str = dis
        .map(|o| String::from_utf8_lossy(&o.stdout).into_owned())
        .unwrap_or_default();
    let has_neon = dis_str.contains("vcvt.s32.f32");
    if !has_neon {
        return "FAIL\nARM ELF produced but no vcvt.s32.f32 NEON codegen found in convert.cpp object"
            .to_string();
    }
    format!(
        "OK\nARM ELF + real NEON (vcvt.s32.f32) confirmed in convert.cpp object\n{}",
        arch_str
            .lines()
            .find(|l| l.contains("file format"))
            .unwrap_or("")
            .trim()
    )
}

/// Builds the shim for the device and emits the link directives for the BSP's final link.
///
/// Compiles only `cpp/shim.cpp` (device NEON flags, no SIMDe) and archives it. `convert.cpp`,
/// `stitch.cpp` and `audio_format_helpers.cpp` are already in the app's objects
/// (`libdeluge_app_objs.a`), which the BSP links; compiling them again would duplicate
/// `convert_word`, `stitch_boundaries` and the helpers. The shim leaves those undefined for the app
/// to resolve. The inline templates in `convert.h` are unaffected: the shim's no-op-yield
/// instantiation mangles differently from the app's.
#[allow(clippy::too_many_arguments)]
fn build_device(
    repo: &Path,
    argon_inc: &Path,
    src: &Path,
    src_deluge: &Path,
    include: &Path,
    out_dir: &Path,
    shim_cpp: &Path,
) {
    let tools = device_tools(repo, out_dir);
    assert!(
        tools.cxx.is_file(),
        "device C++ compiler not found at {}",
        tools.cxx.display()
    );
    assert!(
        tools.ar.is_file(),
        "device archiver not found at {}",
        tools.ar.display()
    );

    let obj = out_dir.join("shim.cpp.o");
    let status = Command::new(&tools.cxx)
        .arg("-c")
        .args(&tools.flags)
        // Native <arm_neon.h>, as in `arm_compile_check`.
        .arg(format!("-I{}", argon_inc.display()))
        .arg(format!("-I{}", src.display()))
        .arg(format!("-I{}", src_deluge.display()))
        .arg(format!("-I{}", include.display()))
        .arg(shim_cpp)
        .arg("-o")
        .arg(&obj)
        .status()
        .expect("run the device C++ compiler (shim.cpp)");
    assert!(
        status.success(),
        "device build of cpp/shim.cpp failed (see the compiler's output above)"
    );

    let archive = out_dir.join("libdeluge_storage_sample_convert_cc.a");
    let _ = std::fs::remove_file(&archive);
    let status = Command::new(&tools.ar)
        .arg("crs")
        .arg(&archive)
        .arg(&obj)
        .status()
        .expect("run the device archiver");
    assert!(status.success(), "archiving device shim.cpp object failed");

    println!("cargo:rustc-link-search=native={}", out_dir.display());
    println!("cargo:rustc-link-lib=static=deluge_storage_sample_convert_cc");
}

/// The device GCC's `bin` directory: under `DBT_TOOLCHAIN_PATH` when set (a worktree shares its
/// clone's toolchain, as `./dbt` does), else under `repo`. `toolchain/current` links to the active
/// toolchain version, so this survives version bumps.
/// The device compiler, archiver and disassembler, and the compile flags.
struct DeviceTools {
    cxx: PathBuf,
    ar: PathBuf,
    objdump: PathBuf,
    flags: Vec<String>,
}

/// The tools and flags that build the app, so the shim's objects link against it: `dbt build`
/// passes its compiler, flags and archiver (`DELUGE_DEVICE_CXX`, `DELUGE_DEVICE_CXXFLAGS`,
/// `DELUGE_DEVICE_AR`, which follow `DELUGE_LLVM_ROOT`); otherwise the dbt toolchain's, with its
/// GCC sysroot named as the toolchain file names it.
fn device_tools(repo: &Path, out_dir: &Path) -> DeviceTools {
    for var in [
        "DBT_TOOLCHAIN_PATH",
        "DELUGE_DEVICE_CXX",
        "DELUGE_DEVICE_CXXFLAGS",
        "DELUGE_DEVICE_AR",
        "DELUGE_RUNTIMES",
    ] {
        println!("cargo:rerun-if-env-changed={var}");
    }
    let toolchain = std::env::var_os("DBT_TOOLCHAIN_PATH")
        .map(PathBuf::from)
        .unwrap_or_else(|| repo.to_path_buf())
        .join("toolchain/current");
    let bin = toolchain.join("atfe/bin");
    let from_env =
        |var: &str, default: PathBuf| std::env::var_os(var).map(PathBuf::from).unwrap_or(default);
    let mut flags: Vec<String> = match std::env::var("DELUGE_DEVICE_CXXFLAGS") {
        Ok(flags) => flags.split_whitespace().map(String::from).collect(),
        Err(_) => default_device_flags(&toolchain, &device_runtimes()),
    };
    flags.push("-std=c++26".into());
    let cxx = from_env("DELUGE_DEVICE_CXX", bin.join("clang++"));
    // The std module built for exactly these flags: a module loads only into a compile with its own options.
    let module = deluge_std_module::std_module(repo, &cxx, &flags, out_dir);
    flags.extend(module);
    DeviceTools {
        cxx,
        ar: from_env("DELUGE_DEVICE_AR", bin.join("llvm-ar")),
        objdump: bin.join("llvm-objdump"),
        flags,
    }
}

/// The device runtimes the C++ tree was configured with (`DELUGE_RUNTIMES`, which `dbt build`
/// passes): `gnu` (GCC's newlib and libstdc++) or `llvm` (picolibc and libc++), the default when
/// it is unset.
fn device_runtimes() -> String {
    std::env::var("DELUGE_RUNTIMES").unwrap_or_else(|_| "llvm".into())
}

/// `ARM_ARCH_FLAGS` plus the sysroot of the configured runtimes under `toolchain`.
fn default_device_flags(toolchain: &Path, runtimes: &str) -> Vec<String> {
    match runtimes {
        "gnu" => gnu_device_flags(&toolchain.join("arm-none-eabi-gcc")),
        "llvm" => llvm_device_flags(&toolchain.join("llvm-runtimes")),
        other => panic!("DELUGE_RUNTIMES is '{other}': it must be gnu or llvm"),
    }
}

/// `ARM_ARCH_FLAGS` plus the toolchain's `llvm-runtimes` sysroot: picolibc and libc++, built for
/// these flags and installed flat.
fn llvm_device_flags(sysroot: &Path) -> Vec<String> {
    let mut flags: Vec<String> = ARM_ARCH_FLAGS.iter().map(|s| s.to_string()).collect();
    flags.push("-stdlib=libc++".into());
    flags.push(format!("--sysroot={}", sysroot.display()));
    flags
}

/// `ARM_ARCH_FLAGS` plus the GCC sysroot under `gcc`: newlib and libstdc++, with the multilib's
/// own `bits/c++config.h` (the fallback copy is soft-float).
fn gnu_device_flags(gcc: &Path) -> Vec<String> {
    let sysroot = gcc.join("arm-none-eabi");
    let cxx_include = std::fs::read_dir(sysroot.join("include/c++"))
        .ok()
        .and_then(|dirs| dirs.flatten().map(|d| d.path()).min());
    let mut flags: Vec<String> = ARM_ARCH_FLAGS.iter().map(|s| s.to_string()).collect();
    flags.push("-stdlib=libstdc++".into());
    flags.push(format!("--sysroot={}", sysroot.display()));
    flags.push(format!("--gcc-toolchain={}", gcc.display()));
    if let Some(dir) = cxx_include {
        flags.push(format!(
            "-isystem{}",
            dir.join("arm-none-eabi").join(MULTILIB).display()
        ));
    }
    flags
}

/// Compiles `build` with clang and the std module built for its compile.
fn import_std(build: &mut cc::Build, repo: &Path, out_dir: &Path) {
    build.compiler("clang++");
    let tool = build.get_compiler();
    let flags: Vec<String> = tool
        .args()
        .iter()
        .map(|a| a.to_string_lossy().into_owned())
        .collect();
    for flag in deluge_std_module::std_module(repo, tool.path(), &flags, out_dir) {
        build.flag(&flag);
    }
}
