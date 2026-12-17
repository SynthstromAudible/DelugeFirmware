//! `import std;` for a build script's C++ compile, built the way `cmake/deluge_std_module.cmake` builds it for the CMake
//! trees.
//!
//! A module's compiled interface (BMI) loads only into a compile with its own target and language options, so
//! [`std_module`] has `scripts/std_module_flags.py` build `std` and `std.compat` with the very compiler and flags the
//! caller compiles with, and hands back the flags that use them: the fixed library headers, `-fmodule-file=` for both
//! modules and the std prelude. They are kept in `OUT_DIR` under a hash of the compiler and flags, so a rerun of the
//! build script with the same compile reuses them.
//!
//! [`device_flags`] are the device's clang flags (`scripts/tasks/task-build.py`), for a build script that compiles for
//! the device without the device build's environment.

use std::path::{Path, PathBuf};
use std::process::Command;

/// The C++ standard the firmware builds with (`DELUGE_CXX_STANDARD`).
pub const CXX_STANDARD: &str = "-std=gnu++26";

/// The hard-float NEON multilib of the device's GCC sysroot (`scripts/tasks/task-build.py`'s `MULTILIB`).
const MULTILIB: &str = "thumb/v7-a+simd/hard";

/// The device's clang compile flags for the GCC toolchain at `gcc` (`toolchain/current/arm-none-eabi-gcc`), as
/// `scripts/tasks/task-build.py` builds them, less its path remapping.
///
/// # Panics
///
/// Panics if `gcc` holds no libstdc++ headers.
pub fn device_flags(gcc: &Path) -> Vec<String> {
    let sysroot = gcc.join("arm-none-eabi");
    let mut versions: Vec<PathBuf> = std::fs::read_dir(sysroot.join("include/c++"))
        .unwrap_or_else(|e| panic!("no libstdc++ headers under {}: {e}", sysroot.display()))
        .filter_map(|entry| entry.ok().map(|e| e.path()))
        .collect();
    versions.sort();
    let cxx_include = versions.first().expect("a libstdc++ version directory");
    vec![
        "--target=armv7a-none-eabihf".into(),
        "-mcpu=cortex-a9".into(),
        "-mfpu=neon-fp16".into(),
        "-mfloat-abi=hard".into(),
        "-mthumb".into(),
        "-mlittle-endian".into(),
        "-stdlib=libstdc++".into(),
        format!("--sysroot={}", sysroot.display()),
        format!("--gcc-toolchain={}", gcc.display()),
        // bits/c++config.h is per multilib, and the fallback copy is soft-float.
        format!("-isystem{}/arm-none-eabi/{MULTILIB}", cxx_include.display()),
    ]
}

/// Builds `std` and `std.compat` for a compile by `compiler` with `flags` (the compile's own, its `-std=` included) and
/// returns the flags that compile adds to import them. `repo` is the firmware checkout, for its scripts.
///
/// # Panics
///
/// Panics if the build fails, with its output.
pub fn std_module(repo: &Path, compiler: &Path, flags: &[String], out_dir: &Path) -> Vec<String> {
    for script in [
        "scripts/std_module_flags.py",
        "scripts/std_module_source.py",
        "scripts/std_prelude.py",
    ] {
        println!("cargo:rerun-if-changed={}", repo.join(script).display());
    }
    let out = Command::new("python3")
        .arg(repo.join("scripts/std_module_flags.py"))
        .arg("--cache")
        .arg(out_dir.join("std_module"))
        .arg("--")
        .arg(compiler)
        .args(flags)
        .output()
        .unwrap_or_else(|e| panic!("run scripts/std_module_flags.py: {e}"));
    assert!(
        out.status.success(),
        "scripts/std_module_flags.py failed:\n{}",
        String::from_utf8_lossy(&out.stderr)
    );
    String::from_utf8(out.stdout)
        .expect("UTF-8 flags")
        .lines()
        .map(str::to_owned)
        .collect()
}
