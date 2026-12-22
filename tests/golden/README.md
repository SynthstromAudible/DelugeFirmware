# Golden data

What the tests compare with, one directory per consumer. The corpus runners that read and record part of it are
in `tests/integration/corpus/` (its README says how they run).

## Layout

One directory per consumer: what reads it, and which registry entry re-records it (`./dbt test --update <entry>`).
C++ specs name a golden by its path under `deluge::test::golden_root()` (`tests/support/test_paths.h`), e.g.
`ui/gfx/oled/icons.pbm`; Python checks by its repository path, and the corpus runners through `driver.GOLDEN`.

| Directory | Holds | Read by | Re-recorded by |
| --- | --- | --- | --- |
| `ui/gfx/` | the gfx primitives' OLED panels (`oled/`) and grid states (`grid/`) | the gfx specs | `unit` |
| `instrument/` | the instrument's answers about every sound of the engine × oscillator-kind matrix, hashed per sound and family (`record_reference.tsv`) | `tests/unit/instruments/classic/composed_state_spec.cpp` | `unit` |
| `ui/shell/` | the shell's popup and overlay panels | the shell specs | `unit` |
| `ui/widgets/` | the UI widgets' panels and grid states | the ui specs | `unit` |
| `ui/views/` | the UI views' grid states (`grid/`) and OLED panels (`oled/`) | the ui specs | `unit` |
| `ui/shell/<script>/` | each level-2 script's snapshots (`tests/ui-scripts/shell/`) | `expect_script_goldens`, in the unit specs and `tests/integration/ui/scenes` | `unit`, `ui-scenes-spec` |
| `ui/menu/`, `ui/scenes/` | the menu's and scenes' panels | `tests/integration/ui/scenes` | `ui-scenes-spec` |
| `ui/app/<script>/` | each level-3 app script's snapshots (`tests/ui-scripts/app/`) | `tests/integration/checks/ui_scripts.py` | `ui-scripts` |
| `render/` | the synth golden masters' presets (`presets/`, made by `presets/make_corpus.py`) and their records (`presets.json`); the render-song generator (`songs/make_render_song.py`) and its records (`songs.json`); synthetic wavetables (`wavetable_pins/`); `compare_renders.py`, which compares two sets of renders | `render_preset.py`, `render_song.py`, `render_card_cache.py`, `streaming_margin.py`, `param_dump.py`, `tools/audible_window/compare.py`, `load_policy.card`, the dsp band-builder and FFT specs, `engine_settings_run.py`, `upgrade_run.py` | `golden-synth` (`presets.json`), each render-song entry (`songs.json`) |
| `songs/` | save(load(song)) hashes (`fixtures.json`) and the committed synthetic songs (`synthetic/`) | `songs_run.py`, `upgrade_run.py`, `model_decode_diff_run.py`, `model_equality_synthetic` | `song-roundtrip` |
| `presets/` | save(load(preset)) hashes (`fixtures.json`) | `presets_run.py`, `upgrade_run.py` | `preset-roundtrip` |
| `cable_decode/` | each file's decoded cables, fingerprinted (`fixtures.json`) | `cable_decode_run.py` | `cable-decode` |
| `param_record/` | each song's recorded lanes, their undo and redo, and its reload (`<song>.txt`) | `param_record_run.py` | `param-record-diff` |
| `audio_clip_edit/` | each song's audio-clip descriptor edits (`<song>.txt`) | `audio_clip_edit_run.py` | `audio-clip-edit-diff` |
| `arrangement_take/` | the arrangement takes' lanes and render (`RS_ARRANGE_TAKE.txt`) | `arrangement_take.py` | `arrangement-take` |
| `session_overdub/` | a continuous-layering overdub's session list and render, undone and redone (`RS_SESSION_OVERDUB.txt`) | `session_overdub.py` | `session-overdub` |
| `upgrade/` | the upgrader's legacy fixtures (`<group>/<name>.<kind>.XML`, each oracle beside its fixture, made by `make_fixtures.py`) and their hashes (`fixtures.json`, keyed by path under `tests/golden/`) | `upgrade_run.py` | `upgrade-differential` |
| `stem_export/` | the stem export's render hash and size (`<fixture>.sha256`) | `stem_export.py` | by hand only (`stem_export.py` says how) |

Record headers stay beside the specs that compile them; their entries list them in `baseline` too, and the loader
accepts any `tests/**/*_records.h` there by its name.
