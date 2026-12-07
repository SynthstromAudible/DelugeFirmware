//! Bakes the identity into the crate.
//!
//! A device image (target_os "none") and `dbt sim` (the `git` feature) report the git state they were built at:
//! - Through `dbt`, the identity is the file `$DELUGE_BUILD_IDENTITY_FILE`, which `scripts/tasks/build_identity.py`
//!   rewrites only when the commit or the dirty flag changes. This script reruns only then, so a build with nothing
//!   changed leaves this crate, and the device crate that depends on it, fresh.
//! - Without that file (a plain `cargo build`), git is asked directly, on every build.
//!
//! Every other build is the fixed `test`, clean, and never reruns, so the test gates link the same binary at every
//! commit.
use std::{env, fs, path::PathBuf, process::Command};

#[path = "src/identity.rs"]
mod identity;

const IDENTITY_FILE: &str = "DELUGE_BUILD_IDENTITY_FILE";

fn main() {
    let read_git = env::var_os("CARGO_FEATURE_GIT").is_some()
        || env::var("CARGO_CFG_TARGET_OS").is_ok_and(|os| os == "none");
    let (commit, dirty) = if read_git {
        println!("cargo:rerun-if-env-changed={IDENTITY_FILE}");
        from_dbt().unwrap_or_else(from_git)
    } else {
        println!("cargo:rerun-if-changed=build.rs");
        (String::from("test"), false)
    };
    println!("cargo:rustc-env=DELUGE_BUILD_COMMIT={commit}");
    println!("cargo:rustc-env=DELUGE_BUILD_DIRTY={}", u8::from(dirty));
}

/// The identity `dbt` wrote, rerunning this script only when the file changes.
fn from_dbt() -> Option<(String, bool)> {
    let path = PathBuf::from(env::var_os(IDENTITY_FILE)?);
    let identity = identity::identity_from_file(&fs::read_to_string(&path).ok()?)?;
    println!("cargo:rerun-if-changed={}", path.display());
    Some(identity)
}

/// The identity git gives now, rerunning this script on every build: no file cargo can watch says whether the work
/// tree changed (`git status` itself rewrites the index).
fn from_git() -> (String, bool) {
    let repo_root = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap()).join("../../../..");
    let git = |args: &[&str]| {
        Command::new("git")
            .args(args)
            .current_dir(&repo_root)
            .output()
            .ok()
            .filter(|out| out.status.success())
            .map(|out| String::from_utf8_lossy(&out.stdout).into_owned())
    };
    let head = git(&["rev-parse", "--short", "HEAD"]);
    let status = git(&["status", "--porcelain"]);
    let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());
    println!(
        "cargo:rerun-if-changed={}",
        out_dir.join("always-rerun").display()
    );
    identity::identity_from(head.as_deref(), status.as_deref())
}
