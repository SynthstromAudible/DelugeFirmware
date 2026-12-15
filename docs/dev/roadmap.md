# Roadmap

Last updated 2026-11-30 (the root-view program's third root scene: the keyboard view is `KeyboardScene`, `KeyboardScreen` deleted, pads and MIDI input on one live-note entry; its second: the performance view is `PerformanceScene`, `PerformanceView` deleted; its first: the audio clip view is `AudioClipScene`, `AudioClipView` deleted; params C5b done: the model names params by target, the automation selection a plugin param; C5a done: the UI names params by plugin id; R2 done: every scene on the UI's ports, and the scenes' link to the app cut; Track A step 3, the Deluge synth's state, done: plans A to E merged into `next`; step 1b-i, instrument events, merged, ed5eb290a; P3d-1d / params C4 merged, 77a23d631; the R1 ratchet in place; D18 fixed; the root-view program placed in wave 3; 3d done; the synth line re-planned as Track A and Track B; the UI read interface as of 2026-11-21). Status marks come from the local specs, ledgers and estate captures as last recorded, not from a fresh code audit. The same material, with diagrams, is in
the Claude Doc "Deluge Firmware Roadmap".

Items marked **(proposed)** are placements that no recorded plan or ruling fixes yet.

## Where things stand

- The model line (P0 to P3c) and the UI line are merged into `next`; the legacy menu is deleted (3d, 06008dfab).
- `next` is 5,938 commits ahead of `main`. `main` is PR-only; local merges go into `next`.
- `ModControllableAudio` and `GlobalEffectable` are deleted (synth Track A step 1, the controls layer and
  `feat/mca-ge-deletion`): an owner's effects are a `model::EffectsOwner`.
- The scenes' direct runtime reads are held at their count by the R1 ratchet. `ShellHostUI` hosts the scenes inside
  the legacy UI stack until the root-view program (wave 3) makes the shell the root.
- Each effect param is declared once (`effects/params.h`); the host chain's table (`host/chains`) and the
  instrument's effect rows are built from them (P3d-1d / params C4, merged 77a23d631).
- Instrument events (Track A step 1b-i, `feat/instrument-events`): note tails are `Voiced`'s, an expression lane's
  change reaches the clip's instrument or the row's drum by address, and a MIDI instrument sends its own CCs.
- Track A step 1b-ii is done: a ModelStack's owner is typed (`model::LaneOwner`), its effects are
  `model::effects_owner_of`, and `ModControllable` is deleted (the `no-mod-controllable` layer rule).
- Track A step 3 (the Deluge synth's state) is done: five plans, A to E, merged. A sound's
  record (`instruments::classic::SoundState`) is composed of its components' states, with a typed `Recall` for a switch back;
  one derived `Config` and one apply path replace the setters; `BlockValues` and `ParamView` replace `VoiceConfig`'s
  settings; an oscillator's runtime is its `SourceResources`. The codec, settings and rules work on the record per
  component; the file's flat layout is the codec's parse form alone, and the tests check the record against its
  recorded answers. A sound's sidechain send and MIDI output are the host's: `project::SoundRouting` on its synth track
  or kit row, a setting group the menus write. Its effects are its `FxSection`, its LFOs' settings `synth::LfoState`.
- Next actions: params C5c and C5d; D7c (the arp's save form) and D7d (its rows on every owner); the C2 spec; the float instrument's voice pool (Track B). D7a and D7b are done: every arp plays and saves its own param set, and a sound's arp rate is its arp's, the base of the matrix's arp-rate destination. The heap D7a's own set moved out of SRAM is in `docs/dev/image_size.md`.

## Target architecture

Every effort is one move: split the monolith into components behind stable, language-neutral interfaces (a C ABI
at language seams). That unlocks per-component language choice, CLAP, fault isolation and restartability.

| Layer | Contents |
| --- | --- |
| Interface (P6) | Menu scenes bound to model addresses; views, learn, param backup follow. The UI's whole contract with the app is `UiEvent` in, reads by address through `ui/scenes/bind`, and writes out as requests through the write ports |
| Project model, engines, effects | Model owns persistent structure, writes are commands, engines play snapshots. Engines are CLAP-shaped (Deluge instrument, clip player); the synth stays C++. Effects are host chains |
| libdeluge | The stable C ABI every component crosses |
| Rust platform | Embassy scheduler, audio/storage/interaction tiers, HAL + BSP in deluge-sdk, async SD stack |
| Supervisor + MMU | Last step, planned |

## Already on next

| Date | Milestone |
| --- | --- |
| 2026-10-19 | SD streaming speed-ups: direct cluster-map reads, read-ahead and directory index, no table rescans |
| 2026-10-18 | Device streaming benchmark, fill trace, loader queue visiting only queued slots |
| 2026-10-15 | SDK ownership: typed SGI/USB0 bindings, SD slot init in Rust |
| 2026-10-13 | Domain split P0 to P3c: standalone model, Deluge instrument boundary, effect components |
| 2026-10-09 | Fault reporting on all vectors, encoder quadrature, Rust panic pattern, dynamic patch cables |
| 2026-09-30 | libdeluge ABI overhaul; GCC device path retired |
| 2026-09-29 | Legacy BSP and C host retired; Embassy emulator; synth golden masters |
| 2026-09-28 | Fibers gone; tier meter and cross-tier ownership; browser listing on the storage tier |
| 2026-08-12 | Clang/LTO device image |
| 2026-08-06 | C-FatFS deleted (Rust filesystem R0 to R4) |
| 2026-07-17 | Embassy host harness: the whole C++ app boots on the host |
| 2026-07-14 | libdeluge file I/O and stream boundary |
| 2026-07-04 | 64-bit clang host sim |
| 2026-06-24 | Resource manager |
| 2026-06-22 | Embassy scheduler |
| 2026-06-21 | Container migration (std containers, ETL strings, ResizeableArray removed) |

## Domain split (model line)

| Phase | Delivers | State |
| --- | --- | --- |
| P0 | Owned words | Done |
| P1 | Standalone model, JSON default save format | Done |
| P2 | Engine boundary: the Deluge instrument | Done |
| P3a to c | Effect components: filters, compressor, sidechain, delay, mod FX, granular, stutter | Done |
| P3d | Host-chain flip, UI on addresses, param tables, delete MCA/GE | 1b done; 1c done (MCA/GE deleted); 1d done (per-effect param tables) |
| P4 | Clip player (live input is one mode) | Not started |
| P5 | Topology + reconciler: track = chain, kit = a `Kit` of `KitRow`s, clip-scoped values, one mapping table | P5-0 to P5-3 done; P5-4 (param state) in progress: a1 done (the param backup retired); then a2 (the lane player), b (offsets), c (Track Link, Reset), d (P5-3's handed-on items); P5-5 (track list) last |
| P6 | Interface | Read half begun: `ui/scenes/bind` readers (P3d-1c step 2); see the UI read interface below |

### P3d-1c execution tree

1. Song-state model completeness: done.
2. Scenes bind to schema rows: done.
3. Scenes ship on device:
   - 3a, SDRAM placement and the device link: done; device flash-test pending.
   - 3b, close the release blockers: done. Every difference from `main` the emulator shows is fixed or accepted
     (`tests/ui-scripts/flows/DIFFERENCES.md`).
   - 3c, ShellMenu on by default: done.
   - 3d, delete the legacy menu: done. The legacy oracles were frozen to data first; the scenes menu is the only
     menu.
4. Delete `ModControllableAudio` and `GlobalEffectable`: done. The P3d-1d per-effect param tables: done.

### UI read interface

The scenes' read side of P6: everything a scene shows comes from a reader that takes an address, never from a
legacy runtime object. Writes already leave as requests through the write ports, and input arrives as `UiEvent`,
so once reads go the same way, the UI's contract with the app has three parts. That makes scenes testable against
fakes with no `Song` and keeps the UI unaffected by changes to the model's storage (P5, ModelStack). It also
keeps the option open to put the UI behind a C ABI.

**Exists.** `ui/scenes/bind` reads the project model by address (`ModelReader`, `SlotReader`, `ChainReader`), and a scene's
context holds one `bind::Ports` for everything the model does not hold. The read ports are `AudioFacts`, `CardFacts`,
`UiFacts`, `SoundFacts`, `ClipFacts`, `TrackFacts`, `Transport`, `Waveforms` and `ui::controls::Facts`; the write ports are
`ClipWrites`, `SoundWrites`, the edit sink, `controls_sink` and `LearnSink`; the call ports are `TransportActions`,
`DeviceActions` (saving the settings, forgetting undo and the five resets), `CardActions`, `MidiFeedback`, `TakeActions`
and `ViewActions`, and `Indicators` is the output port; `MidiDevices` carries the per-device settings, and a device is a
`midi::DeviceId` the host registry maps to its cable. `Catalogue` is the card's one file listing, which a browser's
listing seam claims, lists and reads entries from, and `Favourites` is the browsers' favourites bank. `Waveforms`
answers a waveform by its address: its info, its 16 columns at a window (each a peak, pending or past the end) and where
a voice plays it. The scenes keep no peak cache; the host keeps each file's columns, keyed by the sample's lifetime
serial, and the window, navigation and paint arithmetic are `src/ui/views/waveform/`'s. The device's own settings are the
DEVICE setting group (`project/device_settings.h`), read and written by row through the `DeviceSettings` port
outside any song and its undo; the host stores each row where the device keeps it, and saves the batch when the settings
root closes, never on a write. The ports speak `project::`, `plugin::`, `instruments::classic::`, `effects::`, `ui::controls::`,
`midi::` and `views::waveform::` words only. The host's implementations are in `src/deluge/gui/ui/shell_host/`; the fakes
and the contract cases both run against are in `tests/support/ui/scenes/`. The value tables the menu reads (sync and swing,
note lengths, filter and mod-FX words, reverb presets, arp rhythms, DX7 algorithms, cable polarity, param ids and names)
are neutral. Layer rules keep the model stack, Edits, engine pointers and `currentSong` out of the layer.

**Gap (measured 2026-11-26 with `python3 scripts/check_layers.py --list`).** None for the reads: every scene reads and
acts through the ports, and `scenes-reads-outside-bind` has no rows, with a baseline that may not grow. Left for the
cut: 15 scene files outside `bind/` include `definitions_cxx.hpp` directly, 6 of them in the menu, and
`deluge_ui_scenes` still links `deluge_app`.

| Stage | Wave | Delivers | Needs first |
| --- | --- | --- | --- |
| R1 | 1 | Done: the inventory of the direct reads, shared with the Model lane's ModelStack reader inventory, and the `scenes-reads-outside-bind` include rule (`scripts/layers.toml`), whose per-file baseline in `scripts/layers_baseline.txt` may only fall, so later work adds no new reads | n/a |
| R2 | 2 | In: the ports, their fakes and contract cases, the neutral value tables and the device handles; the menu on ports, with the DEVICE setting group and its port (R2b); the services and overlays on ports, with the transport, its actions, the device's actions and MIDI follow's feedback as ports (R2c-1); the waveform scenes and the recorder on ports, with the waveforms, take, indicator and view-action ports and the waveform view library (R2c-2); the browser, its listing, the context menu and the rename scene on ports, with the catalogue, card-action and favourites ports and the device's resets, and the ratchet at zero (R2c-3). and the cut (R2d): `deluge_ui_scenes` includes no root-level header and links no part of the app, `deluge_scenes_fake` (`tests/unit/ui/scenes/fakes/`) links it whole over the fakes, and `scenes-includes-root-header` and `scenes-link-app` hold it. **Done** | 3d (done) |
| R3 | 3 | Readers re-keyed onto P5's ids (track = chain, kit = a `Kit` of `KitRow`s). The scenes' calls do not change, because addresses are already the API | P5 topology |
| R4 | 4 | P6 closes: `UiEvent`, the readers and the ports are the UI's whole interface. The UI stays C++; a C-ABI form is built only if a non-C++ consumer appears (the model moving to Rust, or an SDK app hosting scenes) | R2, P6 |

**How an R2 stage shows it changes nothing.** Each task plays the UI flows on the x86 host build's virtual clock,
the stage's base binary against HEAD (`tools/ui_flows.py compare --backend host`), and the two must agree on every
snapshot: the virtual clock is deterministic and code layout does not move it, so any difference is behaviour. A
change that touches timing or the device also compares on the emulator (`--backend emu`), which alone sees real
timing, ARM code generation and the PIC.

**After R2:**

- **Legacy's `MarkerType`** (11 files, with its `NOT_AVAILABLE` and `NONE` sentinels) moves onto
  `project::SampleMarker` when the legacy marker code is rewritten; the scenes already name their markers by it.
- **Done: the note editor's bridge is a port.** `bind::NoteEdits` reads and changes a note's and a row's params by
  address; its host still runs the instrument clip view's engines, which the instrument clip lane moves onto
  `edits::SetNoteParams` / `SetRowParams`.

**The waveforms:**

- **Done: the sample-owned peak index** (`src/storage/sample/peaks`, stage 1 of its spec). One lock-free pyramid of
  16-bit peaks per sample, measured in frames: one peak per 256 frames, and each level up one per 16 below. The cluster
  fill folds every converted cluster into it, the recorder folds each take as it writes it, and the background scan
  reads what neither reached. Every column, through the waveforms port and the legacy views alike, is the peak of every
  frame it covers (`sample::waveform_columns`), and the bars scale to the index's range. The overview cache, the
  host's and the clips' peak caches and the samples' running range are gone, and with them the D38 race. Its
  differences from `main` are D188–D191.
- **Done: the peak index's sidecars** (stage 2). What the firmware works out from a sample's audio is kept beside it
  on the card, in `DELUGE/PEAKS/` (one 8.3 file per sample, keyed by its first cluster and checked against its size,
  date-time and shape): its peak index's level 1 and its detected pitches, as tagged sections (`PEAK`, `PTCH`), so
  later data (the time-stretch percussiveness cache, RMS, slice points) is a new section. A sample's sidecar is read
  when it loads, so a file seen before is whole at once and its pitch known without a detection; it is written from
  the idle job when its index completes or grows by a quarter, or a pitch is detected. Level-0 peaks are kept only
  around what was drawn in the last second.
- **Next: hide `DELUGE/PEAKS/`**: the FAT fork's attribute setter is ready (`deluge-sdk` branch
  `feat/fatfs-set-attributes`, version 0.2.1); once that version is released, a byte-channel call marks the folder
  hidden on its first write.
- **Offer `main` the waveform fixes** that `next` lists as accepted differences
  (`tests/ui-scripts/flows/DIFFERENCES.md`, the sample-view rows):
  - the navigator's 32-bit and rounding faults, and the short-waveform and remembered-zoom clamps;
  - the bars' and brightness's divisions by zero and wraps;
  - the scan's 64-bit column bounds;
  - the marker editor's 64-bit columns and writes, its loop-lock sums and its range read after the scan;
  - the ask-again for unreadable columns, and the columns kept per file;
  - the peak index: exact column spans at 16-bit scale, the index's range as the scale, and waveforms filled by use.

  Kate decides whether and when. `main` already clears a forgotten view's columns
  (`origin/main:src/deluge/gui/waveform/waveform_renderer.cpp`, `WaveformRenderer::findPeaksPerCol`), so that fix is
  not offered.
- **The division rule's reach.** The legacy code R2c-2 did not rewrite still divides by runtime divisors: the
  renderer's collapse arithmetic, `pad_leds`' `divide_round_negative`, the timeline's `divide_round_negative` and the
  audio clip scene's bar formatting. Each moves onto `base/divide.h` when its code is rewritten.

Stage placement is **(proposed)**. Exit for R2: the scene specs run against fake ports, and no file in
`src/ui/scenes` outside `bind/` includes `model/`, `modulation/`, `io/`, `processing/`, `storage/` or `playback/`.

### Root-view program

The scenes run inside the legacy UI stack. `gui::ui::ShellHostUI` is a legacy `UI` holding the `Shell`: every scene
opens over a legacy root view, and the host hands that view whatever no scene claims. The program inverts that: the
root views become scenes one at a time, and once none is left the shell is the root and `ShellHostUI` is deleted.

**Exists.** The menu, the sample, MIDI-definition and `.syx` browsers, the recorder, the marker editor, the slicer,
the rename screen and the context menu the menu opens, all hosted by `ShellHostUI`; the first root scene,
`AudioClipScene`, which is the audio clip view (`AudioClipView` is deleted): `gui::ui::ShellRootView` roots it on the
one shell `gui::ui::ShellRuntime` owns, under any menu the guest opens over it, woken every frame while its play cursor
moves (`Scene::frame_driven`); the second, `PerformanceScene`, which is the performance view (`PerformanceView` is
deleted): its FX columns write the song's params through `PerformanceParams`, its layout file is the host's
(`PerformanceLayouts`), and what it leaves to the session or arranger beneath it (their sidebar and encoders, the
exits) goes through `PerformanceRoot`; the third, `KeyboardScene`, which is the keyboard view (`KeyboardScreen` and its
layouts and columns are deleted): a pad reaches it at the press (`Scene::claims_live_pad`, the shell's live pad path),
its notes sound and record through `ClipNotes` on the same live-note entry MIDI input uses (`model/instrument/
live_note.h`), the clip's plain `project::KeyboardState` is written back through `ClipEdits`, and the buttons it leaves
go to `services::ClipControls`, the instrument clip screen's minder arms; `GlobalControls`' root-view arms, whose song browsers the host opens through
`RootViews`; the song load and save browsers (`SongLoadScene`, `SaveScene`), on the browse core the sample browser
shares (`browser::FileBrowse`, `browser::FavouritesRow`), driving the `SongLoader` and `SongSaver` machines through the
`SongLoad`, `SongSave` and `SongPreview` ports, and its preset rows, whose documents the `DocumentSaver` machine
writes through the `PresetSave` port. A root view's spec compares it with the legacy view's answers and frames, frozen before the view went
(`tests/golden/ui/audio_clip_oracle/`, `tests/golden/ui/performance_oracle/`, `tests/golden/ui/keyboard_oracle/`), through the differential driver (`tests/integration/ui/scenes/support/differential/`).

The small-UIs stage runs as five sub-projects (decided 2026-11-27):

| # | Sub-project | Status |
| --- | --- | --- |
| 1 | The differential driver, the root-scene host, the audio clip view as a root scene | Done |
| 2 | The performance view | Done: `PerformanceScene` is the performance view, frozen against legacy's (`tests/golden/ui/performance_oracle/`); the view's 45 `no-param-kind-outside-runtime` entries are gone with it; a press files no undo record of its own (the param write's is the step, and an undo re-derives the lit rows from the song: D233, D234); the menu's editing-mode item closes the menu and sets the view's mode (D236) |
| 3 | The keyboard view | Done: `KeyboardScene` is the keyboard view, its seven layouts and eight sidebar columns rewritten under `ui/scenes/keyboard/`, frozen against legacy's (`tests/golden/ui/keyboard_oracle/`); pads and MIDI input share one live-note entry (`model/instrument/live_note.h`), the note event Track A's plan B builds on; the clip keeps a plain `project::KeyboardState`; D245 to D249 for Kate |
| 4 | The load and save browsers (song, preset, pattern, kit row), a guest | 4a done: the song load and save browsers are scenes, frozen against legacy's (`tests/golden/ui/song_browser_oracle/`). 4b-1 done: the synth, kit, MIDI-preset and kit-row saves are rows of `SaveScene` on the `DocumentSaver` machine (`tests/golden/ui/preset_browser_oracle/`). 4b-2 done: the preset load browser is `PresetLoadScene` on the `PresetLoad` port, over the browse session (`PresetLoadSession`) and the preset acquirer (`PresetAcquirer`) taken out of the legacy UI (`tests/golden/ui/preset_load_oracle/`). 4c done: the pattern and MIDI device saves are `SaveScene` rows, the clip view's MIDI device load opens `BrowserScene`'s definition row, and the pattern load browser is `PatternLoadScene` on the `PatternLoad` port over `PatternLoader` (`tests/golden/ui/pattern_browser_oracle/`); `LoadUI`, `SaveUI` and `SlotBrowser` are gone |
| 5 | The song context menus, and the context menu drawn as present step and view | Done: clear song, the stem export's two and the song menu's MIDI LEARN and SONG MACROS are context-menu descriptors. Rename and qwerty were already views; rename's remaining openers (the arranger's, clip settings', the automation view's) go with those views |

Every port follows four rules: a completeness ledger of the view's arms, each closed by a differential case or a D-row
Kate rules on; widgets another scene also draws are shared in `src/ui/widgets/`; a scene's header states its own
behaviour and rationale, with legacy's proofs in the ledger; per task only the emulator scripts that reach the view,
and the full sweep against `main` once per sub-project.

| Stage | Wave | Delivers | Needs first |
| --- | --- | --- | --- |
| Small UIs | 3 | Done: scenes for the audio clip view, the keyboard view, the performance view, the song, preset, pattern and kit-row load and save browsers, the qwerty and rename screens, the song context menus and the clip view's MIDI-definition browser | R2 |
| Big views | 3 | Scenes for the instrument clip view, the session view, the arranger and the automation view, built on P5's topology (track = chain, kit = a `Kit` of `KitRow`s) beside R3's re-keyed readers | Small UIs; P5 topology |
| Shell as root | 3 | The shell boots into the root scenes; `ShellHostUI` and the glue that forwards input to legacy root views are deleted | Big views |

Exit: the shell is root; `ShellHostUI` deleted.

The big-views stage runs as seven sub-projects (decided 2026-12-01). Each piece lands with its first user, the
instrument clip view's two seams move out first while the legacy views still run, and each sub-project is one branch
merged into `next` and parity-checked on its own. The OLED views reproduce main's screens; the OLED-first designs are
a later migration.

| # | Sub-project | Brings | Status |
| --- | --- | --- | --- |
| 1 | The session view | `ClipLaunch`, `TrackOps`, `track_sidebar`, `section_pad`, the session grid widgets, the clip transitions through the host, Clip Settings, Launch Style and New Clip Type as context-menu descriptors, rename `Clip`; the performance view's sidebar off `sessionView` | Done: `SessionScene` is the root, the legacy `SessionView` deleted (D251, D252) |
| 2 | The arranger | `instance_row`, `Follow`, rename `Output` | Done: `ArrangerScene` is the root, the legacy `ArrangerView` and `RenameOutputUI` deleted; the performance view's arranger sidebar off the scene (D260, D262, D263 and D264 accepted; QA1, QA2, QA4, QA6, QA7, QA8, QA9, QA10, QA11 and QA12 fixed) |
| 3 | The note editing service (the shared base) | `NoteEditSession` behind a port; the legacy instrument clip and automation views and the menu's note editors use it; no view moves; declares the interfaces the three lanes code against | Done on `feat/note-edit-session` (D254; QN6 and QN8 accepted, QN7 fixed: Kate, 2026-12-03); the three lanes branch from it |
| 4 | The instrument clip's edits behind ports | the note-param engine, nudge, quantize, copy/paste and patterns, Euclidean, kit row edits as Edits the legacy view calls | Done on `feat/clip-note-edits`: every note, row, kit-row and clipboard write of the legacy clip and automation views goes through a host on P5's Edits (`NoteEdits`, `NoteRowEdits`, `NoteWrites`, `ClipCommands` re-bodied, `NoteClipboard` added, `ClipEdits` grown); `note_grid`, `accidental_rows` and `row_blink` with goldens (D280, D281; QI2-QI4) |
| 5 | The instrument clip view | the scene, on 4's ports, `note_grid` and widgets; first, nothing outside the UI names the view (square edges into `NoteRow`, audition holds in `live_note`, MIDI drum selection posted to the drain, row colours and the MIDI-transpose scale exit as facts, the tempo encoder through the UI); `instrument_clip_helpers.h` deleted, the quantize gesture shared with automation | Done on `feat/root-instrument-clip`: `InstrumentClipScene` is the root (`FirstApp + 18`); the legacy `InstrumentClipView`, `accidental_rows` and the timeline view family deleted; every root view is now a scene, and the shell as root is next (D290; QI20-QI24, Kate 2026-12-14) |
| 6 | The automation view | `param_shortcut_overview`, the value editor, the context strategy, rename `MidiCc` | Done: `AutomationScene` is the root (`FirstApp + 19`), its three contexts and three modes driven by one context table, its pads through `views::grid::automation_main`; frozen against legacy's (`tests/golden/ui/automation_oracle/`). D300-D319 ruled by Kate: D302, D303, D306-D310, D312, D313, D319 match main; D225, D311, D314, D317 accepted; D315 and D316 kept |
| 7 | Shell as root | `ShellHostUI` and the legacy root-view glue deleted | |

Reserved numbers: the base takes D254-D259 (D254 used) and QN1-QN8 (all settled by Kate). The lanes (scene kinds from `FirstApp + 17`): arranger `+ 17`, D260-D279, QA; instrument clip `+ 18`, clip-note-edits D280-D289 / QI1-QI19, then root-instrument-clip D290-D299 / QI20+; automation `+ 19`, D300-D319, QM.

## Synth line

Two instruments (decided 2026-10-31). The **q31 Deluge instrument** is frozen in sound: legacy patches load and sound
as they always did, and only accepted bug fixes change it, so its remaining work is structural and bit-exact. The
**float instrument** is new: the uniform matrix rules and float arithmetic belong to it from day one.

**Done:** DSP library L0; wave 1 (reverb, DX7, wavetable; NE10 gone); effects as components; the L1 engines and sources;
the L2 voice lifted to `synth::Voice`; the q31 mod matrix (M3) in place of the Patcher, with cables owned by the
instrument (M1); params A, B1, B2, C1a, C1b; the float poly kernels, voice slice, and ladder with drift; the voice
budget.

### Track A: the q31 instrument to the L3 boundary

| Step | Delivers | Needs first |
| --- | --- | --- |
| 1 | The controls layer, then the `ModControllableAudio` / `GlobalEffectable` deletion: `src/ui/controls` (one resolver for knobs, presses, mod buttons, learned MIDI and MIDI follow; owners publish CLAP remote-controls pages through `plugin`; board profiles), then the classes go. Branches: `controls-library`, `controls-root-views` (the root views' knobs, presses and mod buttons go through the library; the legacy knob path is gone), `controls-shape` (owners publish their pages, the library assembles them for any board, CV tracks and MIDI and gate drums have an empty layout, and the instrument's layouts are data) and `controls-learn` (learned MIDI knobs and MIDI follow reach params by address through the library, with takeover state kept by table entry; learned knobs load through the model's codec and the engine plays none) and `mca-ge-deletion` (the classes deleted; an owner's effects are a `model::EffectsOwner`, reached from a ModelStack through the `ModControllable::effectsOwner()` bridge until ModelStack stage 1) are done. P3d-1d / C4 (per-effect tables) is done: each effect param is declared once and both tables' effect rows are built from it; the host chain keeps its flat ids until effect slots (P3d-2) | 3d (done) |
| 1b-i | Instrument events: note tails are `Voiced`'s; an expression lane's change reaches the clip's instrument or the row's drum by address (`model::expressionReceiverOf`); a MIDI instrument sends its own CCs; `ModControllable` is the `effectsOwner()` bridge only, held there by the `mod-controllable-bridge-only` layer rule (done on `feat/instrument-events`) | 1 |
| 1b-ii | The ModelStack owner slot is typed; `ModControllable` and its `effectsOwner()` bridge are deleted: **done** | 1b-i; ModelStack stage 1 |
| 1b-iii | The live-note entry (done, with the keyboard view): a played note's start and end, sounded and recorded, is one call for pads and MIDI input alike (`model/instrument/live_note.h`: `melodic_on`/`melodic_off`, `drum_on`/`drum_off`, `NoteOn`), no UI in it; the note event plan B builds on | 1b-i |
| 2 | Params C2 (UI param reads by address, on the R1 inventory and ratchet: spec, conversion) and C5 (`Kind` and the enums stop being identity outside the runtime and the bridge): C5a is done (the UI names every param by its plugin and target, `project::PluginParam`; the `no-param-kind-outside-runtime` count in `scripts/check_layer_rules.py` holds the rest and may only fall), C5b is done (the model's API, the edits and the model's runtime reads name params by target, and a clip's and the song's automation selection is a `PluginParam`; the legacy views cross to it at their edges), C5d is done (the synth's words `SynthMode`, `OscType`, `LFOType`, `PolyphonyMode`, `SampleRepeatMode` and `kSourceCount` are the synth's, in `src/synth/types/`; the instrument re-exports them and keeps their file names, and the `synth-boundary` rule forbids `instruments/`), C5c (the legacy views) remains. C3 (one store per instance; `ParamBackup` retires) moves to P5, where the param value layers design puts the one param state per instance | 1 |
| 3 | The Deluge synth's state (`instruments::classic::SoundState`, named `DelugeSynth::State` at the split; the state L3 serializes): one state composed of its components' states, one derived render config in place of `SoundSnapshot` and `VoiceConfig`'s settings, a per-block pack, the loaded resources, and one apply path. Five plans, merged: A (query surface), B (config and apply), C (per-block pack), D (resources), E (the composed state, its recorded answers, the routing on the host, the names) | 1b-i |
| 4 | Part 1, voice ownership (done): the Deluge synth owns its voices. `instruments::classic::VoicePool` (`src/instruments/classic/voice_pool.h`) is the only code that edits a sound's voice list: note on and off with their steals and fall-backs, the render loop, and the culls the host's budget asks for; `DelugeSynth::Instance` holds a sound's derived config and its pool, and `DelugeSynth::begin_block` makes each block's values from `synth::HostBlock` and `instruments::classic::SoundBlockFacts`. The app keeps the cull policy (the voice budget) and implements the pool's host (`SoundVoiceHost`). Part 2 (done): an engine registry in place of the note-on `OscType` dispatch, and the DX7 a sound-level engine only, the synth mode DX7, always on (no community feature); a DX7 on one oscillator slot mixed with another oscillator is dropped, a known breaking change the upgrader converts (D4), and the DX7's UI is the mode's (DIFFERENCES D201–D205). Engine stacking (several engine instances per sound, as layers) is the open idea after it | 3 |
| 5 | Layout arc 2 (every library directly under `src/`), then the CLAP alignment arc (vendor the headers, `plugin` on CLAP's types; TODO.md) | can run beside 2 to 4 |
| 6 | Params D (PARAM_MOD, display names, CLAP's double values) and the L3 adapter: a C-ABI `process()`, the reverb a return bus the song owns (a send is a level on a track's channel; this replaced the reverb send as a second output, 2026-12-04), the instrument exporting a `clap_plugin`; stutter decided (the synth carries it, or the host stutters after the compressor) | 1 to 5 |

### Track B: the float instrument

1. The voice pool: banks per sound, a fused bank render (block-only stages whole, then the steppable rest per sample, the mix inside it: F2a), and a part-level configure (a whole-chain reconfigure costs
   about 2,700 cycles per lane per block). P1 done on `feat/float-voice-pool` (unmerged, stacked on
   `feat/float-warp-w0`): `fp::VoicePool`, the stage contract and adaptive Mono / Poly2 / Poly4 banks, proven against
   a fake chain. P2 done: the float voice slice's voice as pool stages, the `float_pool` bench and its bank cost table
   (on the census's mix of part counts the adaptive banks cost 31 % less than Poly4 banks only). P3, the host side,
   next. The warp engine's W1 is done on the same branch: its voice source as a pool stage, benched (a Poly4 bank of
   the warp voice costs 8.5× the BLEP voice's). W2 (params, `WarpControls`, the save record, the settings crossfade,
   goldens) waits on the float instrument's param and matrix rules.
2. Ladder oversampling: Kate's call (aliasing measured at −26 to −27 dB at resonance 3.5).
3. Its rule set: the uniform matrix rules parked on `window/matrix` (Tasks 3 to 5), and a float matrix evaluator.
4. The instrument itself, built against the L3 interface from the start **(proposed)**: two different instruments
   behind one boundary prove it better than one foreign engine, so it takes Plaits' place as the proof.

### Side lanes

- The SampleSource port and the P4 clip player (time-stretch, pitch detection home).
- Voice budget follow-ons: Long 19's audio clips, the audio tier's eviction reserve.
- The DSP performance items in TODO.md.

## DSP still in the app

| Area | Where | Size (lines) | State |
| --- | --- | --- | --- |
| DX7 app glue | `src/deluge/processing/dx7` | small | Kernels in `dsp/fixed/dx7`; the device keeps `neon_fm_kernel.s` for modern no-input and bus-input ops |
| Wavetable loading | `src/deluge/storage/wave_table` | 1.2k | Render, hard sync, FFT and band building in the DSP library; loading and the holder app-side |
| Time-stretch, sample playback | `model/voice/voice_sample`, `model/sample/sample_read_lease` | 1.4k+ | The stretcher and the read head are rewritten (`src/dsp/fixed/timestretch/`, `src/synth/sources/sample/`, `src/dsp/fixed/sample_read/read_head.h`); the voice-sample's own render is left; belongs with P4 |
| Pitch detection | `model/sample/pitch_scan`, `synth/source/live/live_pitch_shifter` | ~0.3k + shifter | App-side; no plan entry names it |
| Voice adapter | `src/deluge/model/voice` (`SoundVoice`, `VoicePart`, `voice_setup`) | n/a | The kernel is `synth::Voice` in `src/synth/voice`; the slot and the pool are the instrument's (`src/instruments/classic/voice_pool.h`); `SoundVoice` is that slot over the app's `VoicePart` (ports, playback guides); note-on setup and the sample adapter are app-side |
| Oscillator tail | VA shapes, VCA and wave-scale duality | n/a | Frozen in the q31 instrument; the unified forms belong to the float instrument |

## Long-term ordering

Four waves across five lanes. Shipping the UI on device is the one hard gate: the model deletions cannot start
until the legacy menus are gone; they are deleted, so the model deletions are unblocked.

| Lane | 1 Ship the UI | 2 Retire legacy | 3 Topology, clips | 4 Long term |
| --- | --- | --- | --- | --- |
| UI shell | Done: 3b blockers, 3c flip, R1 read ratchet; flash-test 3a | Done: 3d legacy menus deleted, oracle specs frozen; R2 reads behind `bind` | Root-view program (small UIs, the big views with P5, then the shell as root and `ShellHostUI` deleted); kit rows and mapping-table UI; R3 readers on P5 ids | P6 interface (R4) |
| Model | ModelStack plan, inventory of readers (shared with R1) | Delete MCA/GE, P3d-1d, stack out of param and undo paths | P5 topology + reconciler, stack out of clip and sequencer | Allocation-free render | 4 | P5-5's exit (structural); the resource families below (not P5) | (proposed) See "The allocation-free render" below |
| ModelStack deleted |
| Synth | Done: FM/DX7, wavetable, reverb, voice lift, M3 matrix | Track A 1 to 2 (MCA/GE, C4, C5a and C5b done; D7, C2, C5c and C5d; C3 with P5); Track B voice pool | Track A 3 and 4 done (the synth's state, voice ownership, the engine registry and the DX7 as a sound-level engine); Track A 5 (layout and CLAP arcs), engine stacking; SampleSource and P4 clip player; float instrument | Track A 6: L3 adapter, both instruments behind it; external `.clap` hosting |
| Platform, storage | Device flash-tests, USB-MIDI fix push, live-bug triage | Tier B sync callers, tier D comments, FS-lock queue wait | Allocator redesign, libdeluge hard wall | Supervisor + MMU, warm restart |
| Release, features | UI branch into `next`, nightly with both corpora | `next` to `main` PR, port #5049 follow-ups | Merge each phase, merge `main` into `next` often | Faster-than-real-time export |

### Ordering rules

1. **Ship before delete.** The new menu is flash-tested on device before the legacy one is removed.
2. **Plan before retiring the ModelStack.** Every plan touching a stack-taking path says what it adds to or
   removes from the retirement.
3. **The q31 instrument keeps its sound.** Only bug fixes Kate accepts change it; sound changes (uniform matrix
   rules, VCA and wave-scale unification) go to the float instrument.
4. **Lanes own disjoint directories** so worktrees merge cleanly. Golden baselines, the test registry and CMake
   lists are touched by one lane at a time.
5. **Scenes read through `bind`.** New scene code reads by address through `ui/scenes/bind`; code a plan already
   touches moves its reads there as it goes. The R1 ratchet (`scenes-reads-outside-bind`) enforces this.

### When the big replacements land

| Replacement | Wave | Needs first | State |
| --- | --- | --- | --- |
| Legacy menus (SoundEditor, menu_item) | 2 | 3b closed, 3a flash-tested, oracle specs frozen | Deleted |
| `ModControllableAudio`, `GlobalEffectable` | 2 | Legacy menus gone | Deleted |
| ModelStack stage 1: params by address | 2 | MCA/GE gone; automation recording, the notify chain and AutoParam projection re-keyed; `Consequence::revert` keeps its stack until the new undo | S1a done: a param address resolves to a `bridge::LaneTarget` with a typed owner; the param Edits, param undo, the projections and lane swaps, and the model's cable owner reads use it; owners have their ids from adoption. S1b done: the stack's owner slot is a typed `model::LaneOwner` and `ModControllable` is deleted. S1c done: the notify chain (every `notifyParamModifiedInSomeWay`, the clip's `expectEvent`, the sound's smoothing, the delay's hook and its deferred notify) reads a `LaneTarget` on either tier, and `no-new-model-stack-in-params` counts the stack names left under `modulation/`. S1d done: recording takes a `LaneTarget` on both tiers; a recorded write names its working copy by a slot handle with a generation, so the render resolves no address (`paramStackOnRender` is gone); the clip's timing for a write comes from `bridge::lane_timing`. Stage 1 is complete but for undo's API, which waits for the new undo |
| ModelStack stage 2: clip, note-row, sequencer chain on ids | 3 | P5 topology and reconciler | kit-row addressing done (P5-2d: row bridge, kit by lane, `note-row-stacks` ratchet); note editing and clip launch (P5-3) done; P5-4a1: no manager moves between owners (the param backup and steals gone); lane timing (P5-4a2, the lane player) left |
| Scenes' direct runtime reads (54 files) | 2 | 3d (done); R1 ratchet (done) | Readers exist for settings, slots and chains; (proposed) |
| `ShellHostUI`, the legacy UI hosting the shell | 3 | R2; P5 topology for the big views | The root-view program |
| ModelStack deleted | 4 | P6; the wave-1 inventory shows no readers left | (proposed) |
| Patch cable data | Done | n/a | Per clip in the model beside the depth lanes (`DocParamManager::cables`, P5-4a1) |
| Patch cable runtime (Patcher to a replacement mod matrix) | Done | n/a | M3: the q31 matrix program and evaluator, bit-exact (abd530faa) |
| `OscType` switch to persistent per-voice engines | 3 | Track A step 3; bit-exact, since the q31 sound is frozen **(proposed)** | `renderOsc` deleted; VA and wavetable engines persist per voice-source; the note-on `OscType` dispatch remains until Track A step 4 part 2 |
| `Voice`, `Sound::render` to `synth::Voice` | Done | n/a | Slices a to f done; the kernel is `deluge::synth::Voice`, held by `SoundVoice` |

### The allocation-free render

The render never allocates: `RP-ALLOC` (golden-synth's render-allocation count, reported but not gated today) becomes
a gate at 0, and the render-thread allocator guard becomes a hard trap. Two groups of work stand before it; they touch
different code and can run in parallel.

1. **Structural (P5).** The render stops making or reshaping model objects: an instrument take's clip staged, not
   cloned on the render ("the render stages, never makes"); linear recording's start at a count-in's end handed to the
   interaction tier (`TODO.md`); the render's model writes (P5-4d); param state as published per-(instance, clip) sets
   the lane player swaps by pointer, allocated on the interaction tier (P5-4a2); the render walking only the published
   topology snapshot, its fallback lists gone (P5-5).
2. **Resources and DSP (not P5)** (`docs/dev/rt_allocation_audit.md`, `TODO.md`): sample cluster slots on the render
   (the slab pool); `ObjectPool` misses for voices, voice samples and stretchers; the 62 golden cases that allocate
   (the pitch shifter's histories, the perc cache's first fill, sample-cache growth); the audio tier never evicting
   (after the voice budget).

The flat render plan (approach B: no engine object graph, state arrays keyed by id) follows P5's exit; the
allocation-free render does not need it.

### Worktrees

| Lane | Worktrees | Directories owned | Collision risk |
| --- | --- | --- | --- |
| UI shell | Off `next`; R2, then the root-view program | `src/ui/scenes`, `src/ui/shell`, `gui/ui` | Scene binding tables |
| Model | One worktree off `next`: the params C line (MCA/GE deletion done) | `src/project`, model bridges, `processing/sound` | Shares Song code with every lane; merge first |
| Synth | The float instrument (Track B), beside Track A | `src/synth`, `dsp/float` | Golden baselines and the test registry |
| Platform, storage | Two: tier B sync callers; FS-lock and streaming | Storage, Rust BSP crates | Low; the device flash-test queue is the bottleneck |
| Release | The main checkout, merges only | n/a | Local merges go into `next`, never `main` |

Each worktree needs `DBT_TOOLCHAIN_PATH` set, not a symlinked `toolchain/`. Verify before a merge with the
nightly tier and both `DELUGE_SONG_CORPUS` and `DELUGE_LEGACY_CORPUS` set.

## Parallel lines

| Line | State | Open |
| --- | --- | --- |
| UI parity vs `main` | `tools/emu_parity.py`; D7, D14, D17, D18 fixed | Every remaining diff needs a fix or Kate's acceptance |
| Tier invariants | A and C done and merged; cooperative cluster-loading pump removed; `audioRoutineLocked` retired (a tick hold, a re-entry guard and a tier check; 3 `races.txt` rows closed) | B (convert sync callers, then enforce); D (~130 "storage owner" comments); `changeInstrument`'s tick hold waits for M4 |
| SD streaming | Rust async loader on; loader table-scan dropouts fixed | 12x queue wait under load from the FS lock; hardware ear-check |
| Rust BSP, hardware | M5 code-complete | Hardware validation; flash-test async-SD and the libdeluge relocations |
| Live bugs | USB-MIDI misdecode on device (fixed locally, unpushed) | Empty-preset heap corruption; E199 preview cluster; voice-output 2-tap low-pass |
| Deferred | Allocator redesign, supervisor and MMU split | Gap docs: libdeluge boundary spec, component catalog, CLAP integration, SVC ABI. Backlog: immediate-mode UI |

## Merge train

1. The UI line is in `next` (3d merged 2026-11-12).
2. Open the `next` to `main` PR.
3. Before each merge, run the nightly tier with both corpus variables set; without them the preset and upgrade
   gates fail or go absent.
4. Port the #5049 SD-perf follow-ups from `main`.
5. Each merge of `main` into `next` writes the merged `main` commit to `scripts/main_citation_ref` and runs
   `python3 scripts/check_doc_hygiene.py --strict`; an `origin/main:` citation whose file or symbol that commit lacks
   is rewritten in the merge.

Biggest risk: the gap to `main` grows with every `next` merge, and the device flash-tests (3a, async-SD,
relocations) are still outstanding.

## Tracking

This file is the roadmap of record. Update the status columns when a step lands, and link each phase to its spec
and ledger. Use GitHub issues only for items that ship independently, such as the live bugs above.
