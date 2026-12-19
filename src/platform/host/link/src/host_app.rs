//! Links the host-built C++ `deluge_app` and its integration scenarios into a host binary: this
//! crate's own under `host_app`, and `tests/harness/golden_vt_render`, whose build script calls
//! [`link`] (link arguments do not reach dependents).
//!
//! The objects come from the CMake host tree `./dbt test` builds; this script never invokes CMake.

use std::collections::HashSet;
use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

use crate::link::{
    EFATFS_ROOTS, SAMPLE_STREAM_ROOTS, collect_objs, force_link_roots, hash_objs_content,
    live_outputs,
};

/// A closure with fewer objects than this is incomplete: an interrupted `ninja`, or a build tree
/// whose objects its build graph does not list. Linking it would fail with a wall of undefined
/// symbols that says nothing about why.
const MIN_SURVIVING_OBJECTS: usize = 300;

/// Archives the host app's objects and emits every link argument the binary needs.
pub fn link(repo_root: &Path, out_dir: &Path) {
    let build_dir = resolve_build_dir(repo_root);
    assert_build_dir_matches_repo_root(&build_dir, repo_root);

    // lld stops after 20 errors by default; show the whole list. The arm-linux (qemu) link uses GNU
    // ld, which has no cap and rejects the flag.
    if env::var("TARGET").as_deref() != Ok("armv7-unknown-linux-gnueabihf") {
        println!("cargo:rustc-link-arg=-Wl,--error-limit=0");
    }
    // No Rust code calls `deluge_app_init` by name, so without a root lld never extracts
    // `deluge.cpp.o`, and `--gc-sections` strips the app down to its global constructors.
    force_link_roots(&["deluge_app_init"]);
    force_link_roots(&SAMPLE_STREAM_ROOTS);
    force_link_roots(&EFATFS_ROOTS);

    let app_objs_dir = build_dir.join("app/CMakeFiles/deluge_app.dir");
    let scenario_objs_dir = build_dir.join("scenarios/CMakeFiles/deluge_scenarios.dir");
    let live = live_outputs(&build_dir, "build.ninja");
    let objs = collect_closure(&live, &app_objs_dir, &scenario_objs_dir);
    let archive = out_dir.join("libdeluge_app_objs.a");
    let hash = format!("{:016x}", hash_objs_content(&objs));
    let stamp = out_dir.join("host_app_objs_hash.txt");
    let prev = fs::read_to_string(&stamp).ok();
    // Objects rebuilt with the same content (a touched file, a ccache hit) keep the archive and its
    // mtime, so nothing downstream relinks.
    if prev.as_deref() != Some(hash.as_str()) || !archive.is_file() {
        let _ = fs::remove_file(&archive);
        // Host `ar`: these are host objects.
        let status = Command::new("ar")
            .arg("crs")
            .arg(&archive)
            .args(&objs)
            .status()
            .expect("run host ar");
        assert!(
            status.success(),
            "archiving the host deluge_app objects failed"
        );
    }

    emit_staleness_hash(&app_objs_dir, &hash, prev.as_deref(), &stamp);
    link_closure(&build_dir, &archive);
    link_runtime();

    println!("cargo:rerun-if-changed={}", app_objs_dir.display());
    println!("cargo:rerun-if-changed={}", scenario_objs_dir.display());
}

/// The CMake host tree: `DELUGE_HOSTAPP_BUILD_DIR`, else `build/host-app` (the tree `./dbt test`
/// builds), else the older `build-embassy-hostapp` where only that one exists.
///
/// The `rerun-if-env-changed` is what makes repointing the variable safe: without it Cargo has no
/// record of the old value and would keep linking the last archive.
fn resolve_build_dir(repo_root: &Path) -> PathBuf {
    println!("cargo:rerun-if-env-changed=DELUGE_HOSTAPP_BUILD_DIR");
    env::var("DELUGE_HOSTAPP_BUILD_DIR")
        .map(PathBuf::from)
        .unwrap_or_else(|_| {
            let current = repo_root.join("build/host-app");
            let older = repo_root.join("build-embassy-hostapp");
            if !current.is_dir() && older.is_dir() {
                older
            } else {
                current
            }
        })
}

/// Panics unless `build_dir` was configured from this checkout.
///
/// A tree configured from another checkout (a stale `DELUGE_HOSTAPP_BUILD_DIR`, another worktree)
/// holds that checkout's objects, and linking them would test code this checkout does not have.
/// The host app's CMake root is `src/platform/host/`, not the repository root.
fn assert_build_dir_matches_repo_root(build_dir: &Path, repo_root: &Path) {
    let cache_path = build_dir.join("CMakeCache.txt");
    let Ok(cache) = fs::read_to_string(&cache_path) else {
        panic!(
            "no CMake host tree at {}. Build it first: ./dbt test --build-only golden-vt-render",
            build_dir.display()
        );
    };
    let home_dir = cache
        .lines()
        .find_map(|l| l.strip_prefix("CMAKE_HOME_DIRECTORY:INTERNAL="))
        .unwrap_or_else(|| {
            panic!(
                "no CMAKE_HOME_DIRECTORY in {} — not a CMake build tree?",
                cache_path.display()
            )
        });
    let home_dir = PathBuf::from(home_dir).canonicalize().unwrap_or_else(|e| {
        panic!(
            "{}'s CMAKE_HOME_DIRECTORY ({home_dir}) does not exist: {e}",
            cache_path.display()
        )
    });
    let expected = repo_root.join("src/platform/host").canonicalize().unwrap();
    assert!(
        home_dir == expected,
        "{} was configured from {}, not this checkout's {}: DELUGE_HOSTAPP_BUILD_DIR names the \
         wrong tree",
        build_dir.display(),
        home_dir.display(),
        expected.display(),
    );
}

/// The app's and the scenarios' objects the build still produces, sorted, each registered with
/// `rerun-if-changed` (a directory watch only fires when an object is added or removed).
fn collect_closure(
    live: &HashSet<PathBuf>,
    app_objs_dir: &Path,
    scenario_objs_dir: &Path,
) -> Vec<PathBuf> {
    for dir in [app_objs_dir, scenario_objs_dir] {
        assert!(
            dir.is_dir(),
            "host C++ objects not found at {}. Build them first: \
             ./dbt test --build-only golden-vt-render",
            dir.display()
        );
    }
    let mut objs = Vec::new();
    let mut skipped = Vec::new();
    collect_objs(app_objs_dir, live, &mut objs, &mut skipped);
    collect_objs(scenario_objs_dir, live, &mut objs, &mut skipped);
    // Checked even with nothing skipped: a truncated tree has too few objects and no orphans.
    assert!(
        objs.len() >= MIN_SURVIVING_OBJECTS,
        "only {} host objects are live outputs of the build ({} skipped): the build tree is \
         incomplete, or was not built from this checkout. Skipped: {skipped:#?}",
        objs.len(),
        skipped.len(),
    );
    objs.sort();
    for o in &objs {
        println!("cargo:rerun-if-changed={}", o.display());
    }
    objs
}

/// Threads the objects' content hash through `rustc-env`, so rebuilt objects force a relink, and
/// records it in `stamp` for the next run's comparison.
fn emit_staleness_hash(app_objs_dir: &Path, hash: &str, prev: Option<&str>, stamp: &Path) {
    if prev != Some(hash) {
        println!(
            "cargo:warning=host app objects at {} changed ({} -> {hash}); relinking",
            app_objs_dir.display(),
            prev.unwrap_or("<none>"),
        );
    }
    fs::write(stamp, hash).expect("write host_app_objs_hash.txt");
    println!("cargo:rustc-env=DELUGE_APP_OBJS_HASH={hash}");
}

/// Links the app archive and its static libraries as one group, because the C++ and Rust sides
/// call each other. The host tree's layout differs from the device tree's: the legacy DSP library
/// sits under `app/`, and the DSP library's archives under `dsp/`.
fn link_closure(build_dir: &Path, archive: &Path) {
    const DEPS: [(&str, &str); 33] = [
        ("printf", "libeyalroz_printf.a"),
        ("dsp", "libdeluge-dsp-fixed.a"),
        ("dsp", "libdeluge-dsp-float.a"),
        ("instruments-float", "libdeluge_instruments_float.a"),
        ("synth", "libdeluge_synth.a"),
        ("base", "libdeluge_base.a"),
        ("base", "libdeluge_base_modules.a"),
        ("serialization", "libdeluge_serialization.a"),
        ("music", "libdeluge_music.a"),
        ("midi", "libdeluge_midi.a"),
        ("control", "libdeluge_control.a"),
        ("project", "libdeluge_project.a"),
        ("ui/controls", "libdeluge_ui_controls.a"),
        ("instruments-classic", "libdeluge_instruments_classic.a"),
        ("effects", "libdeluge_effects.a"),
        ("host-chains", "libdeluge_host_chains.a"),
        ("ui/gfx", "libdeluge_ui_gfx_oled.a"),
        ("ui/gfx", "libdeluge_ui_gfx_grid.a"),
        ("ui/widgets", "libdeluge_ui_widgets_core.a"),
        ("ui/widgets", "libdeluge_ui_widgets_oled.a"),
        ("ui/widgets", "libdeluge_ui_widgets_grid.a"),
        ("ui/views/oled", "libdeluge_ui_views_oled.a"),
        ("ui/views/grid", "libdeluge_ui_views_grid.a"),
        ("ui/shell", "libdeluge_ui_shell.a"),
        ("base/notify", "libdeluge_base_notify.a"),
        ("ui/scenes", "libdeluge_ui_scenes.a"),
        ("ui/scenes/bind", "libdeluge_ui_scenes_bind.a"),
        ("app/gui/l10n", "libdeluge_l10n.a"),
        ("level3", "libdeluge_ui_level3.a"),
        ("scenes_spec", "libdeluge_ui_scenes_spec.a"),
        // tests/integration/ui/scenes adds the fakes (guarded) first, so their binary dir is under scenes_spec.
        ("scenes_spec/scenes_fakes", "libdeluge_ui_scenes_fakes.a"),
        // The scenes' specs enter through deluge_spec_main and run on CppSpec's compiled library.
        // tests/integration/ui/scenes is the first in this tree to include spec_main.cmake, so the archive is
        // built in its binary dir.
        ("scenes_spec", "libdeluge_spec_main.a"),
        ("_deps/cppspec-build", "libc++spec.a"),
    ];
    println!("cargo:rustc-link-arg=-Wl,--start-group");
    println!("cargo:rustc-link-arg={}", archive.display());
    for (dir, lib) in DEPS {
        let p = build_dir.join(dir).join(lib);
        assert!(p.is_file(), "missing host library {}", p.display());
        println!("cargo:rustc-link-arg={}", p.display());
        // A change confined to one of these libraries must relink: cargo tracks only what it is told to.
        println!("cargo:rerun-if-changed={}", p.display());
    }
    println!("cargo:rustc-link-arg=-Wl,--end-group");
}

/// Re-adds the C and C++ runtime, which rustc's `-nodefaultlibs` leaves out, grouped for the
/// libstdc++ ↔ libc ↔ libgcc cycle. glibc's libstdc++ brings libsupc++ with it.
fn link_runtime() {
    println!("cargo:rustc-link-arg=-Wl,--start-group");
    for l in ["-lstdc++", "-lm", "-lc", "-lgcc"] {
        println!("cargo:rustc-link-arg={l}");
    }
    println!("cargo:rustc-link-arg=-Wl,--end-group");
}
