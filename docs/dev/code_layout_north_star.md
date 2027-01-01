# Code layout — the north star

Where every piece of the firmware lives once the legacy tree is gone, and the rules that keep it there. The library
*boundaries* are `target_architecture.md` §3 and `target_architecture_north_star.md`; the synth's layers are
`synth_untangling_plan.md` Part 3 and `synth_l1_engine_architecture.md`. This document gives those libraries their
directories.

## Principles

1. **The tree shows the layers.** Directories group by layer, so where a file lives says what it may depend on. A
   reader finds a library by its namespace, and a checker enforces the layering by path.
2. **A path is a namespace.** `deluge::ui::shell` lives at `src/ui/shell/` and is included as `"ui/shell/…"`.
3. **What leaves `src/deluge` is rewritten, not moved.** Code extracted from the legacy tree is redesigned as modern,
   safe, idiomatic C++23 (or later) on the way out: no globals, sentinel ints, macro tables, C arrays with counts,
   out-params or legacy names. Behaviour stays faithful (goldens, parity), form does not. Each extraction is a
   rewrite task with its own spec and review. `src/deluge` is never renamed into a clean name; it shrinks to zero
   and is deleted.
4. **The tree says what a thing is, not what it is written in.** A Rust crate lives in its layer's directory beside
   the C++; a rewrite from one language to the other does not move it.
5. **Plugins are components, not internals.** The Deluge's synth is built from a voice-building library that two
   instruments share (the q31 *classic* and the float *modern*). The host reaches any plugin only through the
   plugin contract, so a second instrument, a foreign engine or an external `.clap` needs no host changes.

## The tree

```
include/libdeluge/        the platform interface: what the platform, the app and deluge-sdk define
third_party/              unmodified vendor code: gsl, printf, the CLAP headers, foreign-engine sources
src/                      directories and CMakeLists.txt only
  base/                   deluge::base       leaf utilities, standard library only; grouped by concern
    numeric/              bits, FPU division, limits, small tables, the A9's high-word multiplies, fixed point
                          (deluge.base.numeric.fixed_point, which the project's values and the knob math use as well
                          as dsp), all modules
    containers/           fixed_vector and segmented_vector, both modules
    concurrency/          the task↔audio publishing primitives, all modules: the publication slot, the SPSC ring,
                          the render's epoch and its retire list
    text/                 number_format: numbers as text (a module)
    notify/               the model→UI dirty-set and notice queue
    alloc/                allocator (crate)
    log/, site/           call-site logging (the event stream's decoder: deluge-sdk's deluge-events)
  serialization/          deluge::serialization  value tree, XML/JSON read and write, semver
  midi/                   deluge::midi       message vocabulary, device ids
  music/                  deluge::music      scales, keys, note lengths
  plugin/                 deluge::plugin     the host↔plugin contract, CLAP-shaped
    types/                the shared param, setting, sync and display vocabulary
  dsp/                    deluge::dsp        L0 kernels: core/, vector/, drivers/, fixed/, fp/
    core/                 deluge.dsp.core: the vocabulary and the kernel framework
    vector/               deluge.dsp.vector: the vector machinery, over Argon (imported as the module argon)
    drivers/              deluge.dsp.drivers: the loops that run kernels over blocks
    fixed/                deluge.dsp.fixed.<dir>: the fixed-point components, a module per directory and sample_format
    fp/                   deluge.dsp.fp.<dir>: the f32 kernels, a module per directory
  synth/                  deluge::synth      the contracts every instrument implements, templated over a numeric
                          backend: deluge.synth.source, .engine and .voice; foreign engines' adapters later
  instruments/            deluge::instruments  one directory per instrument plugin (L3)
    classic/              the q31 instrument: its public modules (types, state, params, patch); audio/ (the
                          render tier, private to it: deluge.instruments.classic.audio.backend (the Fixed backend),
                          .engine_table, .controls, .ports, .sources, .voicing and .engines, and the voice, matrix
                          and modulation family headers); the glue (plugin, codec, legacy file format, sound FX chain,
                          deluge.instruments.classic.drawing), clap/ (its CLAP export)
    modern/               the modern instrument (float arithmetic), by tier: state.cppm (its structure); audio/
                          (the render tier: matrix, voice pool, engine rows, layers; never serialization); the
                          glue (instrument, codec: its own format, drawing)
  effects/                deluge::effects    built-in effects, for the instruments' FX sections and the host's chains
  note_devices/           deluge::note_devices  arpeggiator, transpose, chord
  project/                deluge::project    the project model
  commands/               deluge::commands   the mutation gate and undo
  host/                   deluge::host       the audio host
    sequencer/            transport, playback, clip launch
    chains/               track and master chains
    racks/                kit lanes
    budget/               voice budget and culling policy
    midi/                 MIDI runtime: follow, learn, routing
    clap/                 external .clap hosting
  storage/                deluge::storage
    files/                browse, load and save, the settings store (name order: `name_order`)
    stream/               sample streaming (crate)
    resource/             the resource manager (crate)
    sample/               convert/, fill/, peaks/, reader/, source/ (crates); peaks/ is the sample-owned waveform
                          peak index
  ui/                     deluge::ui
    gfx/                  oled/, grid/, seg7/: pure drawing
    widgets/              core/, oled/, grid/: the immediate-mode toolkit, namespaces
                          deluge::ui::widgets::{core,oled,grid}; a module per header
    views/                pure views: oled/ and grid/ (screens and pad pictures), waveform/ (scroll, zoom,
                          columns, peaks, marker pins); a module per header
    controls/             gold-knob pages, takeover, follow, learned bindings
    l10n/                 string tables
    shell/                the UI runtime: scene stack, input lowering, tick, flush; a module per header
    scenes/               scenes, services and the menu; bind/ is their read and write ports
  app/                    deluge::app        the composition root
    ports/                the host's implementations of the scenes' ports
    companion/            the SysEx companion protocol
  platform/
    device/               the binary linking the app to deluge-sdk
    host/                 the host BSP build and its compat headers; link/ is the host-link build support (crate)
  deluge/                 LEGACY: shrinks to zero, then is deleted
tests/                    mirrors src/: a library at src/<path> is tested under tests/<level>/<path>
```

### Layers

Each layer depends only on the layers listed before it. `base` is open to every library.

| # | layer | libraries | never includes |
|---|---|---|---|
| 1 | vocabulary | `base`, `serialization`, `midi`, `music` | anything above |
| 2 | contract | `plugin` | anything above |
| 3 | audio | `dsp`, then `synth`, then the plugins: `instruments/*`, `effects`, `note_devices` | `project`, `host`, `storage`, `ui`, `app` |
| 4 | model | `project`, then `commands` | `host`, `storage`, `ui`, `app` |
| 5 | runtime | `host`, `storage` | `ui`, `app` |
| 6 | UI | `ui/gfx`, `ui/widgets`, `ui/views`, `ui/controls`, `ui/l10n`, `ui/shell`, `ui/scenes` | `app` |
| 7 | app | `app` | — |

Rules inside the layers:

- **`synth/` names no backend.** Its contracts are templates (`BasicSource<B>`, `BasicEngine<B>`, the voice seam);
  `Fixed` belongs to `instruments/classic`, the float backend to `instruments/modern`. `synth/` includes only `dsp/`,
  `base/` and `plugin/types/` (library `synth`).
- **An instrument's render tier is private to it.** Outside `instruments/classic`, nothing includes or imports
  `instruments/classic/audio` (rule `classic-audio-private`; the legacy runtime's includes are counted debt), as
  `instruments/modern/audio` is reached only by its instrument.
- **Classic's public modules name no runtime.** `deluge.instruments.classic.types`, `.state`, `.params` and `.patch`,
  which the host, the UI and the save format import, name only the plugin types, the effects' param rows and the dsp
  core's numbers, and nothing they reach is the synth, the legacy runtime, the host, the project model or the UI; the
  runtime's collection rows over them live in `host/params/`.
- **Only instruments include `synth/`, and no instrument includes another.** Shared pieces move down into `synth/` or
  `dsp/`; they are never borrowed sideways.
- **The host sees plugins through `plugin/` and each plugin's public headers only**, never `synth/`, `dsp/` or a
  plugin's `detail/`. Engines are loaded by an instrument, never by the host.
- **Foreign L1 engines** live in `synth/engines/<name>/` with their vendor sources in `third_party/`; each instrument
  takes them through its own backend (natively when the numerics match, through the float adapter when not).
  External `.clap` instruments and effects attach in `host/clap/`.
- **The UI's order:** `gfx` < `widgets` < `views` < `controls` < `shell` < `scenes`. `gfx/oled` and `gfx/grid`, and
  `widgets/oled` and `widgets/grid`, never include each other. `shell` knows no model; `scenes` reads and writes
  the model only through `scenes/bind`'s ports, which `app/ports/` implements. `gfx`, `widgets`, `views` and `shell`
  are modules, one per header; `ui/scenes/*` and `ui/controls` become modules per directory when they include no
  legacy header.
- **Consumer-owned interfaces break upward arrows.** A lower library declares the narrow interface it needs and a
  higher one implements it (`dsp`'s `SampleSource`, the scenes' ports); `app` wires them.

### Inside `base/`

`base/` is one layer of small libraries grouped by concern. A concern gets its own directory, CMake target,
`[[library]]` row, README and namespace segment; the root keeps only what every layer uses and no concern owns.

| library | namespace | holds |
|---|---|---|
| `base/` | `deluge::base` | the contract, `panic`, `error`, `function_ref`, `constexpr_for`, the sample rate |
| `base/numeric/` | `deluge::base::numeric` | bits, FPU division, integer limits, small tables, fixed point; `util/`'s math as it leaves |
| `base/containers/` | `deluge::base::containers` | modules: `fixed_vector`, `segmented_vector`; `util/container`'s lists as they leave |
| `base/concurrency/` | `deluge::base::concurrency` | modules: `publication` and `spsc_ring` (`target_architecture.md` §4.2, mechanisms 1 and 2), `snapshot_domain` and `retire_list`; the model retire queue (`src/deluge/util/model_retire_queue.h`) as it leaves |
| `base/text/` | `deluge::base::text` | `number_format` (a module); the pure-text part of `util/`'s string helpers as it leaves |
| `base/alloc/`, `notify/`, `log/`, `site/` | as named | the allocator (and `memory/`'s pools as they leave), notifications, call-site logging |

Inside the layer, a concern may use the root; `containers` and `concurrency` may use `numeric`; any other edge is a
row in `scripts/layers.toml`. Base stays standard library only: a piece that needs `music/` or the card (note names,
the browser's file ordering, now `src/storage/files`) belongs to the library whose meaning it is, not to base.

### Where today's directories go

The libraries that are already clean move as they are; legacy directories are rewritten into their destinations.
The library rows are done (every `src/` row except the `src/*.h` row); the
paths in the left column are the pre-relocation ones.

| today | target |
|---|---|
| `src/foundation` | `base/` |
| `src/notify` | `base/notify/` |
| `src/shell/fixed_vector.h` | `base/containers/` |
| `src/plugin-api` | `plugin/` |
| `src/deluge-project` | `project/` |
| `src/music-theory` | `music/` |
| `src/serialization`, `src/midi` | unchanged |
| `src/synth` | `synth/` (the contracts); the `Fixed` code is `instruments/classic/audio` |
| `src/instruments/deluge` | `instruments/classic/` |
| `src/effects` | `effects/` |
| `src/effects/host_chain` | `host/chains/` |
| `src/gfx` | `ui/gfx/` |
| `src/ui` | `ui/widgets/` |
| `src/shell`, `src/controls`, `src/scenes` | `ui/shell/`, `ui/controls/`, `ui/scenes/` |
| `crates/deluge_alloc` | `base/alloc/` |
| `crates/deluge_resource` | `storage/resource/` |
| `crates/deluge_sample_stream` | `storage/stream/` |
| `crates/deluge_sample_{convert,fill,reader,source}` | `storage/sample/{convert,fill,reader,source}/` |
| `crates/embedded-fatfs` | none: deluge-sdk's crates.io fork (`deluge-embedded-fatfs`) |
| `crates/block-device-*` | none: deluge-sdk's crates.io forks (`deluge-block-device-adapters`, `block-device-driver`) |
| `crates/deluge_rust` | `tests/trees/host/rust/` (test support) |
| `src/gsl`, `src/lib` | `third_party/gsl/`, `third_party/printf/` |
| `src/bsp/rust` | `platform/device/` |
| `src/bsp/rust/harness` | `tests/harness/` |
| `sim` | `platform/host/` |
| `sim/scenes_spec` | `tests/integration/ui/scenes/` |
| `src/*.h`, `src/*.hpp` (board config and layout, `definitions*`, the NEON shim) | dissolved into their owners: `ui/shell/` profiles, `platform/`, `third_party/`, `base/` |

`sample-view` was three things and sits in two places; the third is gone:

| file | target | why |
|---|---|---|
| `divide.h` | `base/numeric/`, with the small-divisor reciprocal divide | the A9 has no integer divide; every layer needs the workaround |
| `peaks.h`, `view.h` | `ui/views/waveform/` | what the screen shows of a waveform: UI value types, owned by the consumer |
| `peak_cache.h` | deleted | the sample-owned peak index (`storage/sample/peaks/`) replaced the host's cache |

The legacy tree's destinations:

| `src/deluge/…` | rewritten into |
|---|---|
| `model/` | `project/`; `commands/` (action, consequence: the history's API is there, over the action logger's steps until the history holds its own); `host/sequencer/` (playback state) |
| `gui/` | `ui/scenes/`, `ui/l10n/`, `ui/gfx/` (colour); `app/` (the shell's host); `deluge/ports/` (the legacy glue, until its callers go). **Done**: the directory is deleted |
| `storage/` | `storage/files/`, `serialization/` |
| `util/`, `memory/` | `base/` |
| `io/` | `midi/`, `host/midi/`, `base/` (debug log) |
| `modulation/` | `plugin/types/` and `deluge.instruments.classic.params` / `.patch` (param vocabulary), `host/params/` (the runtime's param rows), `synth/` (patcher), `host/` (automation), `note_devices/` (arpeggiator) |
| `processing/` | `instruments/classic/` (`Sound`), `host/` (mixing, live input, metronome, stem export) |
| `playback/`, `sequence/`, `sync/`, `runtime/` | `host/sequencer/` |
| `hid/` | `ui/shell/` (input lowering), `ui/gfx/`; `app/` (the pads' timing); `deluge/io/debug/` (the halt screen, beside the fault pattern). **Done**: the directory is deleted |
| `dsp-next/` | `dsp/`, a plain move: it is new code. **Done** (`src/dsp`) |
| `dsp/` | `dsp/` and classic's sources (`instruments/classic/audio/sources/`): done; the time stretcher is rewritten into `src/dsp/fixed/timestretch/` (the playback-side stretcher included), and the legacy directory is deleted |
| `bench/`, `harness/` | `tests/device/bench/`, `tests/harness/` |

## Rules

1. **Directory = namespace segment, in snake_case.** No hyphenated directories; no directory whose namespace differs.
2. **One CMake target per library directory**, named for its path (`deluge_ui_shell`, `deluge_instruments_classic`).
   A library's public headers sit at its root; private ones in `detail/`, which no other library includes.
3. **Includes are bare paths from `src/`.** Vendor headers are system includes from `third_party/` (`<gsl/…>`,
   `<clap/…>`); the C ABI is `"libdeluge/…"`.
4. **One dependency table, one checker.** `scripts/layers.toml` lists every library and what it may include; one
   path-based checker reads it. Every library-boundary rule is a row in that table, and allowlists only shrink. The
   shape gate (`scripts/check_shape.py`) holds every library outside `src/deluge` to the principle-3 checks over whole
   files (clang-tidy's, plus a house check for the one-word ALL-CAPS enumerators its CamelCase lets through), on a
   baseline that only falls.
5. **No new top-level directories.** The checker refuses a `src/<dir>` the table does not name, and any file at the
   `src/` root.
6. **No include path resolves under both roots.** Legacy code includes relative to `src/deluge/`, which precedes
   `src/` on its include path, so a file at `src/X/y.h` shadows nothing only while `src/deluge/X/y.h` does not exist.
   The checker refuses any relative path present under both. The check is per file, so a new `src/storage/` can
   grow beside the legacy `storage/`.
7. **`src/deluge` only shrinks.** A ratchet on its file count refuses additions; code leaves it only by rewrite into
   its destination, and the move gate (`scripts/check_moves.py`) refuses a copy out of it; only `app/` includes it.
8. **Rust crates live in their layer.** Each crate's directory holds its `Cargo.toml`; the root `Cargo.toml` is a
   workspace over every in-tree crate (the `src/**` libraries, the device image, the harnesses and the differentials),
   with one lock. A crate is named `deluge_<path>`; a crate's C header, if it has one, is `include/<crate name>.h`
   in the crate's directory, and C++ reaches the crate only through it. A crate header includes the platform's types
   as `libdeluge/types.h` and `libdeluge/abi.h`.
9. **Tests mirror sources** under `tests/<level>/`; the registry (`tests/registry.toml`) names them by path.
10. **C++23 or later outside `src/deluge`**, in the house names of `src/.clang-tidy` (enumerators `CamelCase`,
    constants `kCamelCase`), and every library has a README stating its rules, which `check_layers.py` counts.

## Getting there

**Step 1: the checker.** `layers.toml` and the single checker go in first, describing today's tree. They absorb the
library-boundary rules now spread over `check_library_boundary.py`, `check_layer_rules.py`, `check_gfx_layer.py`,
`check_synth_boundary.py`, `check_dsp_boundary.py` and `check_platform_boundary.py`, and their allowlists, and add
the top-level and shadowing checks, with today's directories grandfathered in. Nothing moves; the target table
becomes the enforced one.

**Step 2: the relocation pass.** The clean C++ libraries are at their paths, each with the namespace its path calls
for. The Rust crates and the platform directories are at their paths too, each crate that publishes a C ABI with its
header beside it.

`synth/` holds only the contracts; its `Fixed` code is classic's render tier (`instruments/classic/audio`).

**Step 3: `dsp-next` → `dsp/` moved first.** No file collided once the legacy stretcher stepped aside; its rewrite
has since deleted it.

**Step 4 onward: extraction lands in place.** Branches in flight are re-cut to the final paths before they merge;
work started after step 2 uses only final paths.
The existing programs (the UI read interface, the model line, the synth's tracks, the storage lanes) extract from
`src/deluge` by rewrite into their destinations, and `instruments/modern/` is created at its final path.
`src/deluge` is deleted when it is empty; `app/` is the composition root from its first file, never a rename of the
legacy tree.

## When a piece leaves

Step 4 says extraction lands in place; this says when.

**A unit of `src/deluge` leaves once its includes fit its destination.** It fits when it includes only libraries at
or below its destination's layer and legacy units that leave before it. From then on, cleaning it in place costs what
the rewrite costs, and only the rewrite shrinks the legacy tree.

**Until then, work on it in place cuts dependencies and nothing else.** Names, sentinels, out-params, C arrays and
globals are fixed by the rewrite on the way out (principle 3); fixing them in place does that work twice. Cutting an
upward edge (a typed owner in place of a stack, a notice in place of a display call) is never wasted: it is what makes
the unit fit.

**New types are born at their final paths**, even while legacy code is their only caller; `src/deluge` may include
them.

Every plan that touches `src/deluge` says which kind it is:

- an **untangling** plan, naming the upward edges it cuts; or
- an **extraction** plan, rewriting a unit that already fits into its destination, with its own spec, its goldens or
  parity, and the file ratchet going down.

### Where the tree stands (audit of 2026-12-07)

A *unit* is a second-level directory of `src/deluge` (`model/clip`; `util/` for `util`'s own files), given its
destination's layer from the legacy table above. Every quoted include is resolved the way the build resolves it. An
include that reaches a legacy unit or a library of a higher layer than the includer's destination is an *upward edge*.
`bench/` and `harness/` are test code and left out.

**The tree is one cycle.** 58 of the 70 units (1,081 of 1,109 files) form one strongly connected component: each
reaches every other through includes. None of them can leave on its own. The cycle breaks only as its upward edges
are cut: 902 include lines.

**Nine units fit by their includes.** None is in its final form yet. Fitting means nothing blocks the rewrite, not
that the unit can move as it is:

| unit | files | depends on | what leaving takes |
|---|---|---|---|
| `model/scale` | 6 | `music/` only | **done** (`refactor/legacy-facades`): forwarding shims, deleted; their includers name `music/` |
| `gui/fonts` | 1 | `ui/gfx/` only | **done**: a facade, deleted |
| `sync/` (`sd_access`) | 2 | `libdeluge` only | **done**: one forwarding call, inlined; its callers ask `deluge_storage_fs_busy()` |
| `processing/metronome` | 2 | `dsp/` only | a small rewrite into `host/`, deferred until a host library exists for a bigger reason: a namespace, one naming style, a typed `Q<27>` volume, no bare default |
| `version/` | 4 | nothing | **done** (`feat/versioning`): the release version is constexpr in `serialization/release_version.h`, the build identity is `libdeluge`'s `deluge_build_identity()`, supplied by the device crate, and the C++ build runs no git |
| `runtime/` (`app_loop`) | 2 | `libdeluge` only | a rewrite: no global loop or global clock, no `kNoJob`/`kNever` sentinels, house naming. The scheduler type sits below `app/`, which owns the instance |
| `io/` root (`file`, `stream`, `c_path`, `stall_bound`) | 6 | `runtime/` only | a rewrite into `storage/files/`, after `runtime/`: the request/collect calls return values instead of filling out-params, and no C-ABI status crosses the C++ API |
| `model/snapshot` | 2 | `project/` only | probably not leaving at all. It is the legacy engine's write path into the model, its context is a ModelStack's reads, and it goes with ModelStack stage 2 |
| `modulation/action` | 1 | nothing | not leaving. The legacy undo's action kinds go with the legacy undo; `commands/` gets what the new undo designs |

`deluge.h` and `extern.h` include nothing but are not free: they declare definitions that live in the cycle
(`zeroMPEValues`, `readButtonsAndPads`, `picFirmwareVersion`, `factoryReset`, the console log). Each symbol leaves with
its owner.

**The cycle's upward edges**, grouped by the includer's destination:

| includer | upward lines | they reach | the work that cuts them |
|---|---|---|---|
| vocabulary: `util/`, `memory/`, `io/debug` | 21, in eight files | the display, l10n, colour, the audio engine, the card's cluster | consumer-owned interfaces (a debug sink, a string sink); `util/functions.cpp`'s policy moves up to its callers |
| param vocabulary: `modulation/params` | 77, plus includes of `project/`, `synth/`, `instruments/` and `host/chains/` | clips, songs, the players, the bridge | splitting it into `plugin/types/` and `deluge.instruments.classic.params` (the vocabulary and the typed ids), `host/params/` (the collection rows) and `host/` (the runtime) |
| audio: `processing/sound`, `processing/engines`, `model/fx`, `model/voice`, `modulation/patch` and their neighbours | 226 | the bridge, the players, samples, songs, the views | synth Track A, up to the L3 adapter (step 6) |
| model: `model/edits`, `model/project_bridge`, `model/action`, `model/consequence`, `model/note`, `model/topology` | 379 | clips, songs, instruments, playback | P5 and ModelStack stage 2 |
| runtime to UI: `model/clip`, `playback/`, `storage/`, `io/midi` and others | 184 | `gui/views`, the display, l10n, LEDs | the notify queue (`base/notify`): a display call becomes a notice the UI reads |
| UI to app: `gui/`, `hid/` | 15 | `extern.h`, `deluge.h` | dissolving those two headers |

**The order the cycle breaks in:**

1. The units that fit leave now: the two facades are deleted, and the rest are rewritten into their destinations.
   `model/snapshot` and `modulation/action` stay until the ModelStack and the legacy undo they serve are gone.
2. The vocabulary's 21 lines are cut; `util/`, `memory/` and `io/debug` then fit `base/` and are rewritten into it.
   Much of `util/` is replaced by the standard library rather than rewritten.
3. The runtime-to-UI and UI-to-app edges are cut (199 lines). `gui/` and `hid/` are then the top of the legacy
   tree, and the model and runtime no longer include them. That lets the root-view program extract the UI without
   pulling the model with it.
4. Inside the model-and-audio lump, Track A and P5 cut the audio units free of the bridge, the players and the
   model. The classic instrument (`processing/sound` and its neighbours) leaves into `instruments/classic/` once its
   edges to the bridge, the players and `model/sample` are gone; the model units leave into `project/`, `commands/`
   and `host/sequencer/` as ModelStack stage 2 finishes.

The audit counts includes, not symbols. A unit that fits by its includes can still reach a global through an
`extern` declaration, which the extraction plan's spec checks.

## Open

- The instruments' names, `classic` and `modern`, are working names.
