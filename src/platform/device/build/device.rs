//! Links the device image: the linker scripts, and the C++ app from the clang CMake tree.

use std::env;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

use deluge_platform_host_link::link::{
    EFATFS_ROOTS, SAMPLE_STREAM_ROOTS, collect_objs, force_link_roots, live_outputs,
};

/// Emits everything the device link needs.
pub fn link(repo_root: &Path, manifest_dir: &Path, out_dir: &Path) {
    setup_linker_script(manifest_dir, out_dir);
    emit_forced_link_roots();
    let (build_dir, cfg, ar) = resolve_build_dir(repo_root);
    emit_bench_cfg(&build_dir);
    emit_measurement_floor(&build_dir);
    let app_archives = archive_app_objects(repo_root, &build_dir, &cfg, &ar, out_dir);
    link_app_closure(&build_dir, &cfg, &app_archives);
    emit_runtime_link_args(&build_dir);
    emit_size_link_args();
}

/// Copies the memory layout for the active `rtt` feature and the SDRAM fragment into `out_dir`,
/// and points the linker at them. rza1-rt's build script puts `link.x` (its RTT form with `rtt`) on
/// the search path; deluge-bsp's own `memory.x` is off (`default-features = false`), so this
/// image's layout is the one `link.x` INCLUDEs.
fn setup_linker_script(manifest_dir: &Path, out_dir: &Path) {
    let rtt = env::var("CARGO_FEATURE_RTT").is_ok();
    let memory_src = if rtt { "memory_rtt.x" } else { "memory.x" };
    // Not in the crate root: the linker resolves `INCLUDE memory.x` from its working directory
    // before the -L path, so a memory.x there would shadow this one.
    let linker_src = manifest_dir.join("linker");
    fs::copy(linker_src.join(memory_src), out_dir.join("memory.x")).unwrap();
    // Places the app's SDRAM sections and symbols.
    fs::copy(
        linker_src.join("sdram_sections.x"),
        out_dir.join("sdram_sections.x"),
    )
    .unwrap();
    println!("cargo:rustc-link-search={}", out_dir.display());
    // The fragment goes first. lld assigns each input section to the first matching output
    // section in command-line script order, before applying the fragment's INSERTs, and the
    // fragment's patterns that move statics to SDRAM must win over `link.x`'s `*(.bss.*)`.
    println!("cargo:rustc-link-arg=-Wl,-T,sdram_sections.x");
    println!("cargo:rustc-link-arg=-Wl,-T,link.x");
    // libgcc's unwinder searches [__exidx_start, __exidx_end), which `link.x` sets around its own
    // `.ARM.exidx`, left empty now the fragment's `.sdram_exidx` takes the index. An assignment in
    // the fragment loses to `link.x`'s; a --defsym wins over both.
    for (sym, at) in [
        ("__exidx_start", "__sdram_exidx_start"),
        ("__exidx_end", "__sdram_exidx_end"),
    ] {
        println!("cargo:rustc-link-arg=-Wl,--defsym={sym}={at}");
    }
    println!("cargo:rerun-if-changed=linker/memory.x");
    println!("cargo:rerun-if-changed=linker/memory_rtt.x");
    println!("cargo:rerun-if-changed=linker/sdram_sections.x");
}

/// Forces the device entry points that no strong reference would pull into the link.
fn emit_forced_link_roots() {
    force_link_roots(&SAMPLE_STREAM_ROOTS);
    force_link_roots(&EFATFS_ROOTS);
}

/// Resolves the CMake build dir, build config and archiver for the device link, each overridable
/// by its `DELUGE_*` environment variable (each with a `rerun-if-env-changed`, or repointing one
/// would relink the last archive).
///
/// The build dir defaults to `build/`, the tree `dbt build` configures.
///
/// The archiver defaults to the dbt toolchain's `llvm-ar`. `dbt build` passes the one that matches
/// the compiler (`DELUGE_LLVM_ROOT`'s when set): an archiver that cannot read the compiler's bitcode
/// writes an empty index, and the linker then silently pulls in nothing.
fn resolve_build_dir(repo_root: &Path) -> (PathBuf, String, PathBuf) {
    println!("cargo:rerun-if-env-changed=DELUGE_BUILD_DIR");
    println!("cargo:rerun-if-env-changed=DELUGE_BUILD_CONFIG");
    let build_dir = env::var("DELUGE_BUILD_DIR")
        .map(PathBuf::from)
        .unwrap_or_else(|_| repo_root.join("build"));
    let cfg = env::var("DELUGE_BUILD_CONFIG").unwrap_or_else(|_| "Debug".into());
    // `toolchain/current` links to the active toolchain version; DBT_TOOLCHAIN_PATH, when set,
    // names the clone whose toolchain a worktree shares, as `./dbt` uses it.
    println!("cargo:rerun-if-env-changed=DELUGE_DEVICE_AR");
    println!("cargo:rerun-if-env-changed=DBT_TOOLCHAIN_PATH");
    let ar = env::var("DELUGE_DEVICE_AR")
        .map(PathBuf::from)
        .unwrap_or_else(|_| {
            env::var_os("DBT_TOOLCHAIN_PATH")
                .map(PathBuf::from)
                .unwrap_or_else(|| repo_root.to_path_buf())
                .join("toolchain/current/atfe/bin/llvm-ar")
        });
    (build_dir, cfg, ar)
}

/// Sets `cfg(dsp_bench)` when the C++ tree at `build_dir` was configured with `DELUGE_DSP_BENCH`,
/// so a normal image carries none of the bench's boot path.
fn emit_bench_cfg(build_dir: &Path) {
    if cmake_option(build_dir, "DELUGE_DSP_BENCH") {
        println!("cargo::rustc-cfg=dsp_bench");
    }
}

/// The SRAM heap's floor for an image that is never shipped, in bytes.
const MEASUREMENT_HEAP_FLOOR: usize = 80 * 1024;

/// Lowers the SRAM heap's floor (`__sram_heap_floor`, 100 KiB in `linker/sdram_sections.x`) for an image that is never
/// shipped: the rig harness, the audio-timing probe, USB rings in SDRAM, the DSP bench and the streaming bench. Their
/// code and buffers take SRAM a shipping image does not carry, so they may leave a smaller heap than one may.
fn emit_measurement_floor(build_dir: &Path) {
    let feature = ["RIG_HARNESS", "AUDIO_TIMING", "USB_RINGS_SDRAM"]
        .iter()
        .any(|f| env::var_os(format!("CARGO_FEATURE_{f}")).is_some());
    let bench = ["DELUGE_DSP_BENCH", "DELUGE_STREAM_BENCH"]
        .iter()
        .any(|option| cmake_option(build_dir, option));
    if feature || bench {
        println!(
            "cargo:rustc-link-arg=-Wl,--defsym=__sram_heap_floor_test={MEASUREMENT_HEAP_FLOOR}"
        );
    }
}

/// Whether the C++ tree at `build_dir` was configured with the CMake option `name` on.
fn cmake_option(build_dir: &Path, name: &str) -> bool {
    cmake_value(build_dir, name).is_some_and(|value| cmake_true(&value))
}

/// The value of the cache entry `name` (`NAME:TYPE=value`) of the C++ tree at `build_dir`.
fn cmake_value(build_dir: &Path, name: &str) -> Option<String> {
    let cache = build_dir.join("CMakeCache.txt");
    println!("cargo:rerun-if-changed={}", cache.display());
    let text = fs::read_to_string(&cache).ok()?;
    text.lines()
        .filter_map(|line| line.strip_prefix(name)?.strip_prefix(':'))
        .find_map(|rest| {
            rest.split_once('=')
                .map(|(_, value)| value.trim().to_owned())
        })
}

/// CMake's true constants: `1`, `ON`, `YES`, `TRUE`, `Y`, case-insensitive.
fn cmake_true(value: &str) -> bool {
    ["1", "ON", "YES", "TRUE", "Y"]
        .iter()
        .any(|t| value.trim().eq_ignore_ascii_case(t))
}

/// Archives `deluge_app`'s objects (an OBJECT library, so CMake makes no `.a`): those of the
/// sources `src/deluge/sdram_sources.txt` lists into `libdeluge_app_gui.a`, the rest into
/// `libdeluge_app_objs.a`.
///
/// An archive member keeps only its file name, so the SDRAM sources get an archive of their own
/// for `linker/sdram_sections.x` to place their code in SDRAM by.
///
/// # Panics
///
/// If the app has not been built at `build_dir`/`cfg`; the message gives the CMake command.
///
/// Each object gets its own `rerun-if-changed`, since the directory's fires only on add or remove.
fn archive_app_objects(
    repo_root: &Path,
    build_dir: &Path,
    cfg: &str,
    ar: &Path,
    out_dir: &Path,
) -> [PathBuf; 2] {
    let app_objs_dir = build_dir.join(format!("src/deluge/CMakeFiles/deluge_app.dir/{cfg}"));
    if !app_objs_dir.is_dir() {
        panic!(
            "C++ app objects not found at {}. Build them first:\n  \
             cmake --build {} --target deluge_app eyalroz_printf \
             deluge_dsp_fixed deluge_dsp_float deluge_instruments_float deluge_synth deluge_base deluge_base_modules deluge_serialization deluge_music deluge_control deluge_project deluge_ui_controls deluge_instruments_classic deluge_effects deluge_host_chains deluge_midi \
             deluge_ui_gfx_oled deluge_ui_gfx_grid deluge_ui_widgets_core deluge_ui_widgets_oled \
             deluge_ui_widgets_grid deluge_ui_views_oled deluge_ui_views_grid deluge_ui_shell \
             deluge_base_notify deluge_ui_scenes deluge_ui_scenes_bind deluge_l10n",
            app_objs_dir.display(),
            build_dir.display()
        );
    }

    let mut objs = Vec::new();
    let ninja_file = format!("build-{cfg}.ninja");
    let live = live_outputs(build_dir, &ninja_file);
    collect_objs(&app_objs_dir, &live, &mut objs, &mut Vec::new());
    objs.sort();
    for o in &objs {
        println!("cargo:rerun-if-changed={}", o.display());
    }
    println!("cargo:rerun-if-changed={}", app_objs_dir.display());

    let sdram = sdram_sources(repo_root);
    let (gui_objs, objs): (Vec<_>, Vec<_>) = objs.into_iter().partition(|o| {
        let source = o
            .strip_prefix(&app_objs_dir)
            .map(|rel| source_of_object(rel))
            .unwrap_or_default();
        is_sdram_source(&sdram, &source)
    });
    [
        ("libdeluge_app_objs.a", objs),
        ("libdeluge_app_gui.a", gui_objs),
    ]
    .map(|(name, objs)| {
        let archive = out_dir.join(name);
        let _ = fs::remove_file(&archive);
        let status = Command::new(ar)
            .arg("crs")
            .arg(&archive)
            .args(&objs)
            .status()
            .expect("run the device archiver");
        assert!(
            status.success(),
            "archiving deluge_app objects into {name} failed"
        );
        archive
    })
}

/// The entries of `src/deluge/sdram_sources.txt`: paths relative to `src/deluge/`, a directory when
/// it ends in `/`.
fn sdram_sources(repo_root: &Path) -> Vec<String> {
    let list = repo_root.join("src/deluge/sdram_sources.txt");
    println!("cargo:rerun-if-changed={}", list.display());
    let text =
        fs::read_to_string(&list).unwrap_or_else(|e| panic!("cannot read {}: {e}", list.display()));
    text.lines()
        .map(str::trim)
        .filter(|l| !l.is_empty() && !l.starts_with('#'))
        .map(str::to_owned)
        .collect()
}

/// The source an object relative to the app's object directory was built from, relative to
/// `src/deluge/` with `/` separators: `gui/ui/ui.cpp.obj` (or `.o`) is `gui/ui/ui.cpp`.
fn source_of_object(rel: &Path) -> String {
    let parts: Vec<String> = rel
        .with_extension("")
        .components()
        .map(|c| c.as_os_str().to_string_lossy().into_owned())
        .collect();
    parts.join("/")
}

/// Whether `source` (a path relative to `src/deluge/`) is one `sdram_sources.txt` lists.
fn is_sdram_source(entries: &[String], source: &str) -> bool {
    entries.iter().any(|e| {
        if e.ends_with('/') {
            source.starts_with(e.as_str())
        } else {
            source == e
        }
    })
}

/// Emits the app archive and its static libraries as one `--start-group`, because the references
/// are mutual: the C++ app calls the `deluge_*` services, and this crate calls `deluge_app_init`.
fn link_app_closure(build_dir: &Path, cfg: &str, app_archives: &[PathBuf]) {
    let deps: [(&str, &str); 28] = [
        ("printf", "libeyalroz_printf.a"),
        ("src/dsp", "libdeluge-dsp-fixed.a"),
        ("src/dsp", "libdeluge-dsp-float.a"),
        ("src/instruments/float", "libdeluge_instruments_float.a"),
        ("src/synth", "libdeluge_synth.a"),
        ("src/base", "libdeluge_base.a"),
        ("src/base", "libdeluge_base_modules.a"),
        ("src/serialization", "libdeluge_serialization.a"),
        ("src/music", "libdeluge_music.a"),
        ("src/midi", "libdeluge_midi.a"),
        ("src/control", "libdeluge_control.a"),
        ("src/project", "libdeluge_project.a"),
        ("src/ui/controls", "libdeluge_ui_controls.a"),
        ("src/instruments/classic", "libdeluge_instruments_classic.a"),
        ("src/effects", "libdeluge_effects.a"),
        ("src/host/chains", "libdeluge_host_chains.a"),
        ("src/ui/gfx", "libdeluge_ui_gfx_oled.a"),
        ("src/ui/gfx", "libdeluge_ui_gfx_grid.a"),
        ("src/ui/widgets", "libdeluge_ui_widgets_core.a"),
        ("src/ui/widgets", "libdeluge_ui_widgets_oled.a"),
        ("src/ui/widgets", "libdeluge_ui_widgets_grid.a"),
        ("src/ui/views/oled", "libdeluge_ui_views_oled.a"),
        ("src/ui/views/grid", "libdeluge_ui_views_grid.a"),
        ("src/ui/shell", "libdeluge_ui_shell.a"),
        ("src/base/notify", "libdeluge_base_notify.a"),
        ("src/ui/scenes", "libdeluge_ui_scenes.a"),
        ("src/ui/scenes/bind", "libdeluge_ui_scenes_bind.a"),
        ("src/deluge/gui/l10n", "libdeluge_l10n.a"),
    ];

    // The memory routines (`src/platform/mem`) go in whole. Rust's compiler_builtins defines memcpy, memset,
    // memmove and the run-time ABI's __aeabi_mem* weakly, and a linker extracts no archive member for a name a
    // definition it has already loaded satisfies, weak or not. A loaded object's strong definition always wins over
    // a weak one, whatever the order of the inputs. task-build.py's staging checks the image's.
    let memory = build_dir
        .join("src/platform/mem")
        .join(cfg)
        .join("libdeluge_platform_mem.a");
    assert!(memory.is_file(), "missing dep archive {}", memory.display());
    println!("cargo:rerun-if-changed={}", memory.display());
    println!("cargo:rustc-link-arg=-Wl,--whole-archive");
    println!("cargo:rustc-link-arg={}", memory.display());
    println!("cargo:rustc-link-arg=-Wl,--no-whole-archive");

    println!("cargo:rustc-link-arg=-Wl,--start-group");
    for archive in app_archives {
        println!("cargo:rustc-link-arg={}", archive.display());
    }
    for (dir, lib) in deps {
        let p = build_dir.join(dir).join(cfg).join(lib);
        assert!(p.is_file(), "missing dep archive {}", p.display());
        println!("cargo:rustc-link-arg={}", p.display());
        // A change confined to one of these libraries must relink: cargo tracks only what it is told to.
        println!("cargo:rerun-if-changed={}", p.display());
    }
    println!("cargo:rustc-link-arg=-Wl,--end-group");
}

/// Re-adds the C and C++ runtime the app needs, which rustc's `-nodefaultlibs` drops, grouped
/// for their circular references: the runtimes the C++ tree was configured with
/// (`link_runtimes`). The unwind tables C++ unwinding needs are kept,
/// in SDRAM (`linker/sdram_sections.x`).
fn emit_runtime_link_args(build_dir: &Path) {
    let runtimes = link_runtimes(build_dir);
    let libs: &[&str] = match runtimes.as_str() {
        "gnu" => &["-lstdc++", "-lsupc++", "-lc", "-lm", "-lgcc", "-lnosys"],
        "llvm" => &[
            "-lc++",
            "-lc++abi",
            "-lunwind",
            "-lc",
            "-lm",
            "-lclang_rt.builtins",
        ],
        other => panic!("DELUGE_RUNTIMES is '{other}': it must be gnu or llvm"),
    };
    println!("cargo::rustc-cfg=deluge_runtimes=\"{runtimes}\"");
    println!("cargo:rustc-link-arg=-Wl,--start-group");
    for l in libs {
        println!("cargo:rustc-link-arg={l}");
    }
    println!("cargo:rustc-link-arg=-Wl,--end-group");
}

/// The runtimes the C++ tree at `build_dir` was configured with (its `DELUGE_RUNTIMES` cache entry; `llvm`, the
/// default, for a tree without one). `DELUGE_RUNTIMES` in the environment, which `dbt build` passes, must agree: the
/// objects were compiled against the cache's set's headers.
///
/// # Panics
///
/// If the environment names other runtimes than the tree's.
fn link_runtimes(build_dir: &Path) -> String {
    println!("cargo:rerun-if-env-changed=DELUGE_RUNTIMES");
    let configured = cmake_value(build_dir, "DELUGE_RUNTIMES").unwrap_or_else(|| "llvm".into());
    if let Ok(wanted) = env::var("DELUGE_RUNTIMES") {
        assert!(
            wanted == configured,
            "DELUGE_RUNTIMES={wanted}, but the tree at {} is configured for {configured}; \
             ./dbt configure -f --runtimes {wanted}",
            build_dir.display()
        );
    }
    configured
}

/// Link options that shrink the image, which must fit in on-chip SRAM (docs/dev/image_size.md).
///
/// - `--icf=safe` folds functions whose code is identical, such as one template instantiated for
///   types of the same layout. `safe` folds only functions whose address is never taken, so
///   function-pointer comparisons keep their meaning. Folded functions share one address, so a
///   backtrace may name a sibling of the function that really ran.
/// - `snprintf` resolves to `eyalroz_printf`'s `snprintf_`, which the app already links, instead of
///   newlib's, whose floating-point formatter is far larger. It supports every format the app uses.
fn emit_size_link_args() {
    println!("cargo:rustc-link-arg=-Wl,--icf=safe");
    println!("cargo:rustc-link-arg=-Wl,--defsym=snprintf=snprintf_");
}
