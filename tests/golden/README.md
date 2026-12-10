# Golden data

What the tests compare with, one directory per consumer. The corpus runners that read and record part of it are
in `tests/integration/corpus/` (its README says how they run).

## Layout

One directory per consumer: what reads it, and which registry entry re-records it (`./dbt test --update <entry>`).
C++ specs name a golden by its path under `GOLDEN_ROOT` (`tests/support/cmake/golden.cmake`), e.g.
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
| `ui/menu_oracle/` | upstream `main`'s menu answers (below) | `tests/integration/ui/scenes/support/oracle_table.h`, `oracle_files.h` | nothing: rows change by hand to follow `main` |
| `ui/audio_clip_oracle/` | legacy `AudioClipView`'s answers, frozen from the live view before it was deleted: each differential case's frames (`<case>.txt`, format in `support/differential/frozen.h`), a table per spec (`<spec>.tsv`, rows as `support/oracle_table.h` reads them) and OLED pages (`pixels/`) | `audio_clip_differential_spec.cpp`, `audio_clip_scene_spec.cpp`, `timeline_spec.cpp` (through `support/audio_clip_answers.h`) | nothing: they change only to follow `main` (the recording forms are in history: 4bd979895 and 08dbe6290, run with `AUDIO_CLIP_ORACLE_OUT`) |
| `ui/performance_oracle/` | legacy `PerformanceView`'s answers, frozen from the live view before it was deleted: each ported differential case's frames (`<case>.txt`), and as one-frame files the layout file it writes (`layout_file_*.txt`), its answers to outside writes (`outside_*.txt`) and where its exits land (`exit_*.txt`); format in `support/differential/frozen.h` | `performance_differential_spec.cpp` | nothing: they change only to follow `main` (the recording form is in history: c1f53a3e2, run with `PERFORMANCE_ORACLE_OUT`) |
| `ui/keyboard_oracle/` | legacy `KeyboardScreen`'s answers, frozen from the live view: every differential case's frames (`<case>.txt`), its pads, OLED, note log and popups; a frame with a UI over the view carries neither screen nor pads; format in `support/differential/frozen.h` | `keyboard_differential_spec.cpp` | nothing: they change only to follow `main` (the spec writes them while `KEYBOARD_ORACLE_OUT` is set) |
| `ui/session_oracle/` | legacy `SessionView`'s answers, frozen from the live view: every differential case's frames and every seeded walk's, stopped and playing (`<case>_(stopped).txt`, `<case>_(playing).txt`), and as one-frame files where each way back from a clip's view lands (`back_*.txt`) and each way out of the song menu's learn and macros (`exit_*.txt`); its pads, OLED, popups and model (the song, the launch log, the root and transition, and the view's LEDs, which the scene's own-shell comparison leaves out); a frame with a UI over the view carries neither screen nor pads; format in `support/differential/frozen.h` | `session_differential_spec.cpp` | nothing: they change only to follow `main` (the spec writes them while `SESSION_ORACLE_OUT` is set, on `card-preset-load.card`) |
| `ui/note_edit_oracle/` | the live instrument clip and automation views' answers, frozen before their note-editing state moved into `NoteEditSession`: every differential case's frames and every seeded walk's, stopped and playing (`<case>_(stopped).txt`, `<case>_(playing).txt`); its pads, OLED (the guest's, a menu over the view), popups and model (each clip's rows and notes, the undo depth, the press count, the held auditions, the selected row, the UI mode and the root, and for a transition case the transition store's rows 0-9); format in `support/differential/frozen.h` | `note_edit_differential_spec.cpp` | nothing: they change only to follow `main` (the spec writes a case with no file while `NOTE_EDIT_ORACLE_OUT` is set) |
| `ui/clip_note_edits_oracle/` | the live instrument clip and automation views' note edits, frozen before their writes move onto hosts: every differential case's frames and every seeded walk's, stopped and playing (`<case>_(stopped).txt`, `<case>_(playing).txt`); its pads, OLED, popups and model (each clip's rows and notes, the undo depth, the views' press and audition state, the rows each step asked to repaint and the rows that changed without being asked for, the lit LEDs), and on each case's last frame the undo log (each step's type, the song after every undo and every redo); format in `support/differential/frozen.h` | `clip_note_edits_differential_spec.cpp` | nothing: they change only to follow `main`, or a change merged from `next` that moves its frames for a stated reason (the spec writes a case with no file while `CLIP_NOTE_EDITS_ORACLE_OUT` is set) |
| `ui/arranger_oracle/` | legacy `ArrangerView`'s answers, frozen from the live view before its deletion, the arranger scene's reference: 331 files, the 166 cases of `arranger_differential_spec.cpp` (every differential case's frames and every seeded walk's), stopped and playing (`<case>_(stopped).txt`, `<case>_(playing).txt`; a case that starts a stem export when stopped is frozen playing only); its pads, OLED, popups and model (each track (an audio track's input too) and its instances, the arrangement-only clips, the scroll, zoom and follow mode, the arranger's interaction memory, the transport, the undo depth, the root and the animation, the tick squares beside the frame and the LEDs, and for a transition case the transition store's rows 0-9); format in `support/differential/frozen.h` | `arranger_differential_spec.cpp` | nothing: they change only to follow `main` (legacy's view is gone, so no case is added to them) |
| `ui/arranger_oracle_facts.txt` | what legacy `ArrangerView` answered beside its frames, frozen from the live view before its deletion: each transition case's state after every input and frame, the transport's flags tick by tick under the status pads, a stem export's screens, and the sidebar, tick squares and held track's names under the automation view's arranger context; one `key<TAB>value` a line, a list's items keyed `<list>/<index>`, screens in hex (`support/arranger_facts.h`) | `arranger_differential_spec.cpp`, `shell_root_view_spec.cpp` | nothing: they change only to follow `main` |
| `ui/automation_oracle/` | the live automation view's answers, frozen before their port: each lane edit's lanes, popups and CC label after its gesture (`edits/<case>.txt`); a MIDI CC's rename opened from the param editor, each case's frames with CC 74's label (`rename/<case>.txt`); and the automation scene's reference once legacy `AutomationView` is deleted (`cases/`): 1154 files, the 577 cases of the automation differential (every ledger case's frames and every seeded walk's), stopped and playing (`<case>_(stopped).txt`, `<case>_(playing).txt`), its pads, OLED, popups and model (every automated lane and its nodes, each clip's and the song's selected param, the editor's type, the undo and redo depths and the last step's type, then the mode, the context, the note-edit session's presses and auditions, the root and current UI, the interpolation and pad-selection toggles, the menu over the view and the owned LEDs); 1010 are legacy's frames, 144 the scene's own where `main` decides the case (the velocity fold, the unfolded note editor's changes and where `next`'s legacy draws what `main` does not) or where the scene draws a CV clip's walked param editor as `main` does (ledger row 218, open), the scene's frames in an instrument clip's context carry legacy's mute and audition columns (legacy is their reference until the instrument clip lane's sidebar lands); and `cases/reference.tsv` names each file's side and its evidence: for the scene's the snapshot on `main` (b6d9dafcd) to confirm at the flip or the row, and the sidebar taken from legacy, for a fixes' case its row (the freezer refuses a kept file whose line would change); format in `support/differential/frozen.h` | `automation_edits_spec.cpp`, `rename_scene_spec.cpp`, the `automation_differential*_spec.cpp` files (through `support/automation_ledger.h`) | nothing: they change only to follow `main` (the specs write a case with no file while `AUTOMATION_EDITS_ORACLE_OUT` or `RENAME_CC_ORACLE_OUT` is set, and `freeze/automation_oracles_spec.cpp` writes every case with no file and the reference file while `AUTOMATION_ORACLE_OUT` is set) |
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

## Menu reference tables (`ui/menu_oracle/`)

Upstream `main`'s menu answers, one row per answer, which the menu's scenes specs check it against
(`tests/integration/ui/scenes/support/oracle_table.h` reads them; every spec that reads a table also checks it asked every
row). A row is `path<TAB>column<TAB>values…`: the path names what answered (a menu node by its child positions
under its root, a setting case, a shortcut cell), the column the question, the values the answer. `pixels/` holds
panels as PBM, `pads/` the main grid's pad images: eight lines from the top row (y = 7) down, each sixteen `r,g,b`
triples separated by spaces (`tests/integration/ui/scenes/support/oracle_files.h` reads both, and a spec that reads them checks it
read every file under its own prefix).

Fields are raw bytes: only tab, newline and backslash are escaped, so a glyph byte such as the flat sign (0x81 in
`menu_ranges.tsv`) is stored as it is and the files are not always valid UTF-8.

These are reference data, not recordings: nothing in the tree regenerates them. Change a row only to follow `main`,
reading its source with `git show origin/main:<path>`, and name that source in the commit.

The rows were frozen from `next`'s legacy menu at 16b2d012b, before it was deleted, and audited against `origin/main`
96c002803 by reading code, not by regenerating them (nothing can produce the rows from `main`): every one of the 86
`fix` and `feat` commits since the merge base 4cdf49002 that touches the menu items, `gui/l10n` or the runtime
settings was reviewed, the other 114 such commits were scanned for changes to titles, options, ranges, relevance and
learn, and a sample of items was checked against `main`'s source. Refactors were assumed to preserve behaviour where
their diffs changed no answer. Rows changed since the freeze followed `main` (`b0aee86a8`, `cb63476d1`). The rows hold
`main`'s answer except where they differ from `main` and the difference is accepted, each a row of
`tests/ui-scripts/parity/DIFFERENCES.md`: the sample repeat titles (D149), the delay's three types (D155), the
community features `main` has and `next` removed (D156) and the audio clip attack's write (D157).

Where an answer is a model value main's item left behind rather than text the item returned, the row is that value as
the port's `bindings::read` reads it after main's write: the first value of every `write/<v>` row, and the
`sweep/<path>` rows (each drum's value after main's affect-entire sweep). The second value of a `write/<v>` row is
main's own read of the item.
