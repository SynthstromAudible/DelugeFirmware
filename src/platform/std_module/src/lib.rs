//! `import std;` for a build script's C++ compile, built the way `cmake/deluge_std_module.cmake` builds it for the CMake
//! trees.
//!
//! A module's compiled interface (BMI) loads only into a compile with its own target and language options, so
//! [`std_module`] builds `std` and `std.compat` with the very compiler and flags the caller compiles with, and hands back
//! the flags that use them: the fixed library headers (`--overlay`), `-fmodule-file=` for both modules and the std prelude
//! (`-include`, `scripts/std_prelude.py`). The module sources and the prelude come from the same scripts the CMake trees
//! run. Results are kept in `OUT_DIR` under a hash of the compiler and flags, so a rerun of the build script with
//! the same compile reuses them.
//!
//! [`device_flags`] are the device's clang flags (`scripts/tasks/task-build.py`), for a build script that compiles for
//! the device without the device build's environment.

use std::collections::hash_map::DefaultHasher;
use std::hash::{Hash, Hasher};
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
/// Panics if the compiler finds no `libstdc++.modules.json` or a step fails, with the step's output.
pub fn std_module(repo: &Path, compiler: &Path, flags: &[String], out_dir: &Path) -> Vec<String> {
    for script in ["scripts/std_module_source.py", "scripts/std_prelude.py"] {
        println!("cargo:rerun-if-changed={}", repo.join(script).display());
    }
    let mut hasher = DefaultHasher::new();
    (compiler, flags).hash(&mut hasher);
    let dir = out_dir.join(format!("std_module_{:016x}", hasher.finish()));
    let sources = dir.join("sources");
    let overlay = dir.join("overlay");
    let std_bmi = dir.join("std.pcm");
    let compat_bmi = dir.join("std.compat.pcm");
    let prelude = dir.join("prelude.h");
    let uses = vec![
        format!("-isystem{}", overlay.display()),
        format!("-fmodule-file=std={}", std_bmi.display()),
        format!("-fmodule-file=std.compat={}", compat_bmi.display()),
        format!("-include{}", prelude.display()),
    ];
    if prelude.is_file() && std_bmi.is_file() && compat_bmi.is_file() {
        return uses;
    }
    std::fs::create_dir_all(&dir).expect("create the std module directory");

    let manifest = output(
        Command::new(compiler)
            .args(flags)
            .arg("-print-file-name=libstdc++.modules.json"),
    );
    let manifest = PathBuf::from(manifest.trim());
    assert!(
        manifest.is_absolute() && manifest.is_file(),
        "{} finds no libstdc++.modules.json",
        compiler.display()
    );
    run(Command::new("python3")
        .arg(repo.join("scripts/std_module_source.py"))
        .arg(&manifest)
        .arg(&sources)
        .arg("--overlay")
        .arg(&overlay));
    // libstdc++'s include directory: std.cc is in its bits/. Its backward/ holds <strstream>, which clang's bare-metal
    // driver does not search.
    let include = library_include(&manifest);
    let module_flags = |cmd: &mut Command| {
        cmd.args(flags)
            .args(["-w", "-Wno-reserved-module-identifier"])
            .arg(format!("-isystem{}", overlay.display()))
            .arg(format!("-isystem{}", include.join("backward").display()));
    };
    let deps = dir.join("std.d");
    let mut list = Command::new(compiler);
    module_flags(&mut list);
    run(list
        .arg("-M")
        .arg("-MF")
        .arg(&deps)
        .args(["-x", "c++"])
        .arg(sources.join("std.cppm")));
    run(Command::new("python3")
        .arg(repo.join("scripts/std_prelude.py"))
        .arg(&deps)
        .arg(&include)
        .arg(&prelude));
    let mut std = Command::new(compiler);
    module_flags(&mut std);
    run(std
        .arg("--precompile")
        .arg(sources.join("std.cppm"))
        .arg("-o")
        .arg(&std_bmi));
    let mut compat = Command::new(compiler);
    module_flags(&mut compat);
    run(compat
        .arg(format!("-fmodule-file=std={}", std_bmi.display()))
        .arg("--precompile")
        .arg(sources.join("std.compat.cppm"))
        .arg("-o")
        .arg(&compat_bmi));
    uses
}

/// The include directory of the library whose `modules.json` is `manifest`: the parent of the directory its `std` source
/// is in (`bits/std.cc`).
fn library_include(manifest: &Path) -> PathBuf {
    let text = std::fs::read_to_string(manifest).expect("read the modules manifest");
    let key = "\"source-path\"";
    let at = text
        .find(key)
        .expect("a source-path in the modules manifest")
        + key.len();
    let rest = &text[at..];
    let start = rest.find('"').expect("a source-path value") + 1;
    let end = start + rest[start..].find('"').expect("a closed source-path value");
    let source = manifest.parent().unwrap().join(&rest[start..end]);
    let source = source.canonicalize().unwrap_or(source);
    source
        .parent()
        .and_then(Path::parent)
        .expect("std.cc's include directory")
        .to_path_buf()
}

fn run(cmd: &mut Command) {
    let out = cmd.output().unwrap_or_else(|e| panic!("run {cmd:?}: {e}"));
    assert!(
        out.status.success(),
        "{cmd:?} failed:\n{}",
        String::from_utf8_lossy(&out.stderr)
    );
}

fn output(cmd: &mut Command) -> String {
    let out = cmd.output().unwrap_or_else(|e| panic!("run {cmd:?}: {e}"));
    assert!(
        out.status.success(),
        "{cmd:?} failed:\n{}",
        String::from_utf8_lossy(&out.stderr)
    );
    String::from_utf8(out.stdout).expect("UTF-8 compiler output")
}
