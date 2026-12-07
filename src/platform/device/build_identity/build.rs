//! Bakes the identity into the crate: from git for a device image (target_os "none") or with the `git` feature
//! (`dbt sim`), rereading it on every build; otherwise the fixed `test`, clean, which never reruns, so the test gates
//! link the same binary at every commit.
use std::{env, path::PathBuf, process::Command};

#[path = "src/identity.rs"]
mod identity;

fn main() {
    let read_git = env::var_os("CARGO_FEATURE_GIT").is_some()
        || env::var("CARGO_CFG_TARGET_OS").is_ok_and(|os| os == "none");
    let (commit, dirty) = if read_git {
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
        // Re-read on every build: no file cargo can watch says whether the work tree changed (`git status` itself
        // rewrites the index).
        let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());
        println!(
            "cargo:rerun-if-changed={}",
            out_dir.join("always-rerun").display()
        );
        identity::identity_from(head.as_deref(), status.as_deref())
    } else {
        println!("cargo:rerun-if-changed=build.rs");
        (String::from("test"), false)
    };
    println!("cargo:rustc-env=DELUGE_BUILD_COMMIT={commit}");
    println!("cargo:rustc-env=DELUGE_BUILD_DIRTY={}", u8::from(dirty));
}
