//! Link helpers shared by the device link and the host link, which `golden_vt_render`'s build script
//! reaches through [`host_app`](crate::host_app).

use std::collections::HashSet;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

/// The `deluge_sample_stream_*` C ABI, kept whole in the link whether or not the C++ app
/// references each symbol (`deluge_sample_stream_get_asset_id` has no C++ caller).
pub const SAMPLE_STREAM_ROOTS: [&str; 6] = [
    "deluge_sample_stream_open",
    "deluge_sample_stream_close",
    "deluge_sample_stream_set_geometry",
    "deluge_sample_stream_get_asset_id",
    "deluge_sample_stream_set_asset_id",
    "deluge_sample_stream_read_at",
];

/// The efatfs mount C ABI. Each has a C++ caller; the roots keep the link intact if a refactor
/// drops the last one.
pub const EFATFS_ROOTS: [&str; 3] = [
    "deluge_efatfs_mount",
    "deluge_efatfs_remount",
    "deluge_efatfs_cluster_size",
];

/// The static archives a CMake tree's link closure lists (cmake/deluge_link_closure.cmake), in link order: in the
/// tree at `build_dir`, closure `name`'s `<config>.txt` for a multi-config tree, its `closure.txt` otherwise.
///
/// Each archive, and the list, is a `rerun-if-changed` input: a change confined to one library must relink, and cargo
/// tracks only what it is told to. Panics, naming the tree to configure or build, when the list is missing or empty or
/// names an archive that is not there: there is no list to fall back on.
pub fn read_closure(build_dir: &Path, name: &str, config: Option<&str>) -> Vec<PathBuf> {
    let file = build_dir
        .join("link_closure")
        .join(name)
        .join(match config {
            Some(config) => format!("{config}.txt"),
            None => "closure.txt".to_string(),
        });
    println!("cargo:rerun-if-changed={}", file.display());
    let text = fs::read_to_string(&file).unwrap_or_else(|e| {
        panic!(
            "{}: {e}; configure {} first",
            file.display(),
            build_dir.display()
        )
    });
    let archives: Vec<PathBuf> = text
        .lines()
        .filter(|line| !line.is_empty())
        .map(PathBuf::from)
        .collect();
    assert!(
        !archives.is_empty(),
        "{} lists no archive; reconfigure {}",
        file.display(),
        build_dir.display()
    );
    for archive in &archives {
        assert!(
            archive.is_file(),
            "missing archive {}; build {} first",
            archive.display(),
            build_dir.display()
        );
        println!("cargo:rerun-if-changed={}", archive.display());
    }
    archives
}

/// For the build script of a crate whose Cargo tests call C++: links closure `name` of the configured and built CMake
/// test tree `DELUGE_CPP_TREE` names (`DELUGE_CPP_CONFIG`'s list in a multi-config tree, Debug by default), with the
/// C++ runtime. Without `DELUGE_CPP_TREE`, or for a bare-metal target, it links nothing: a final link (the device
/// image, the host app) takes that C++ from its own tree's closure.
///
/// The archives go out as libraries, not link arguments: cargo gives a build script's link arguments to its own
/// crate's targets only, and the tests of every crate above this one link them too. Unbundled, each final link takes
/// them where they are. They go out dependents first, the reverse of the closure: a linker that reads archives once
/// each, in order (GNU ld), then finds a library's definitions after the references to them.
pub fn link_test_closure(name: &str) {
    println!("cargo:rerun-if-env-changed=DELUGE_CPP_TREE");
    println!("cargo:rerun-if-env-changed=DELUGE_CPP_CONFIG");
    let Ok(tree) = std::env::var("DELUGE_CPP_TREE") else {
        return;
    };
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("none") {
        return;
    }
    let tree = PathBuf::from(tree);
    let config = std::env::var("DELUGE_CPP_CONFIG").unwrap_or_else(|_| "Debug".into());
    let multi_config = tree
        .join("link_closure")
        .join(name)
        .join(format!("{config}.txt"))
        .is_file();
    for archive in read_closure(&tree, name, multi_config.then_some(config.as_str()))
        .into_iter()
        .rev()
    {
        let library = archive
            .file_name()
            .and_then(|n| n.to_str())
            .and_then(|n| n.strip_prefix("lib"))
            .and_then(|n| n.strip_suffix(".a"))
            .unwrap_or_else(|| panic!("{} is not a lib<name>.a archive", archive.display()));
        let directory = archive.parent().expect("an archive has a directory");
        println!("cargo:rustc-link-search=native={}", directory.display());
        println!("cargo:rustc-link-lib=static:-bundle={library}");
    }
    println!("cargo:rustc-link-lib=dylib=stdc++");
    println!("cargo:rustc-link-lib=dylib=m");
}

/// Emits `-Wl,-u,SYM` for each symbol, forcing it as a link root. Each symbol is listed on its own,
/// not one per object, because `--gc-sections` prunes unreached function sections individually.
pub fn force_link_roots(syms: &[&str]) {
    for sym in syms {
        println!("cargo:rustc-link-arg=-Wl,-u,{sym}");
    }
}

/// Every output the CMake tree at `build_dir` still builds, as paths under `build_dir`.
///
/// `ninja_file` is the tree's build file: `build.ninja`, or `build-<config>.ninja` in a
/// multi-config tree. The ninja run is the one CMake configured the tree with (its cache's
/// `CMAKE_MAKE_PROGRAM`), so this needs no ninja on `PATH`.
pub fn live_outputs(build_dir: &Path, ninja_file: &str) -> HashSet<PathBuf> {
    let cache = build_dir.join("CMakeCache.txt");
    let cache_text = fs::read_to_string(&cache)
        .unwrap_or_else(|e| panic!("failed to read {}: {e}", cache.display()));
    let ninja = cache_text
        .lines()
        .find_map(|l| l.strip_prefix("CMAKE_MAKE_PROGRAM:FILEPATH="))
        .unwrap_or_else(|| panic!("{} names no CMAKE_MAKE_PROGRAM", cache.display()));
    let output = Command::new(ninja)
        .arg("-C")
        .arg(build_dir)
        .args(["-f", ninja_file, "-t", "targets", "all"])
        .output()
        .unwrap_or_else(|e| panic!("failed to run {ninja}: {e}"));
    assert!(
        output.status.success(),
        "`{ninja} -C {} -f {ninja_file} -t targets all` failed: {}",
        build_dir.display(),
        String::from_utf8_lossy(&output.stderr)
    );
    println!(
        "cargo:rerun-if-changed={}",
        build_dir.join(ninja_file).display()
    );
    String::from_utf8_lossy(&output.stdout)
        .lines()
        .filter_map(|l| {
            l.rsplit_once(": ")
                .map(|(path, _rule)| build_dir.join(path))
        })
        .collect()
}

/// Collects every object under `dir` that the build still produces (is in `live`, from
/// [`live_outputs`]) into `out`, and every other one into `skipped`.
///
/// Ninja never deletes the object of a source that was deleted or moved to another target, and
/// archiving one links a second definition of everything its source defined, or references to
/// symbols that no longer exist. A moved source still exists, so only the build graph can tell its
/// leftover object from a live one.
pub fn collect_objs(
    dir: &Path,
    live: &HashSet<PathBuf>,
    out: &mut Vec<PathBuf>,
    skipped: &mut Vec<PathBuf>,
) {
    for entry in fs::read_dir(dir).unwrap() {
        let p = entry.unwrap().path();
        if p.is_dir() {
            collect_objs(&p, live, out, skipped);
        } else if p.extension().is_some_and(|e| e == "obj" || e == "o") {
            if live.contains(&p) {
                out.push(p);
            } else {
                println!(
                    "cargo:warning=skipping {}: the build no longer produces it",
                    p.display()
                );
                skipped.push(p);
            }
        }
    }
}

/// A hash of an object closure's paths and bytes, to force a relink when the objects change.
///
/// Cargo relinks only when a build script's output changes. When objects are rebuilt in place (say,
/// a tree reconfigured with `-fsanitize=thread`) the archive path in the link args stays the same,
/// so without this Cargo can keep linking an archive of stale objects. Not cryptographic: it only
/// has to tell one build's closure from the next.
pub fn hash_objs_content(objs: &[PathBuf]) -> u64 {
    use std::hash::Hasher;
    let mut hasher = std::collections::hash_map::DefaultHasher::new();
    for o in objs {
        hasher.write(o.to_string_lossy().as_bytes());
        let bytes = fs::read(o)
            .unwrap_or_else(|e| panic!("failed to read {} for staleness hash: {e}", o.display()));
        hasher.write(&bytes);
    }
    hasher.finish()
}
