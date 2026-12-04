# Edit Catalog

The authoritative "what's left" checklist for the M2 structural write funnel (migration plan
`project_model_migration_plan.md`). Every persistent-state mutation becomes a `deluge::edits::Edit`;
**M2 is done when every row below is a landed Edit** (or explicitly out of scope). Each M2 phase
(M2b–M2g) checks off its rows. `RECORD`/`ARRANGEMENT_RECORD` are recorded-input, not UI Edits —
they stay on the reconcile path (formalised at M4), never reified as Edits.

One row per `ActionType` (`src/deluge/model/action/action.h`). A single ActionType may map to
several Edits (e.g. `NOTE_EDIT` → add / remove / nudge / …); those land across phases.

| ActionType | Edit(s) | Addressed target | Phase | Status |
|---|---|---|---|---|
| `PARAM_UNAUTOMATED_VALUE_CHANGE` | `SetParamValue` | param lane (`ParamAddress`) | M1b/M1c | **landed** |
| `AUTOMATION_DELETE` | `DeleteParamAutomation` | param lane | coda | **landed** |
| `AUTOMATION_PASTE` | `PasteParamAutomation` | param lane | coda | **landed** |
| `NOTE_EDIT` | `AddNote` / `RemoveNote` | note-row (`NoteRowAddress`) | P5-3d1 | **reversible by id** — `ReversibleEdit`s resolving a `RowTarget`; the inverse is the row's notes (`SetRowNotes`); the engine's own note records held off while they apply (`NoteRecordsByEdit`) |
| `NOTE_EDIT` (values) | `SetNoteParams` / `SetNoteVelocities` / `SetRowParams` | notes (`NoteSpan`s) / note-row (`RowAddress`) | P5-3d2a | **reversible by id** — detent turns of velocity, probability, iterance, fill; inverse `SetRowsNotes` (`NOTE_PARAMS`) or `SetRowState` (`ROW_PARAMS`, the default restored, a made row taken away) |
| `NOTE_EDIT` (transpose) | `MoveNotes` | clip | P5-3d2a | **reversible by id** — the screen transpose; inverse `SetRowsNotes` of sources and destinations, a row it makes emptied by undo |
| `NOTE_EDIT` (pad entry) | `PlaceNote` / `RemoveNotes` / `SetNoteLength` | note-row (`RowAddress`, `NoteSpan`) | P5-3d2b | **reversible by id** — the `NoteWrites` port and the clip view's presses; inverse `SetRowNotes` runs; a pitch's row made by a place is kept by undo |
| `MISC` (mute) | `SetRowMute` | note-row | P5-3d2a | **reversible by id** — the mute pad and a kit's learned mute; inverse the mute before |
| `NOTE_TAIL_EXTEND` | (none) | note-row | — | **dead ActionType** — never created via getNewAction (only in the enum + name table, like `NOTEROW_ROTATE`). Note-tail changes are recorded under note-length paths. No Edit. |
| `NOTE_NUDGE` | `NudgeNote` | note-row | P5-3d1 | **reversible by id** — per held pad, joining one step; inverse `SetRowNotes`; the automation and MPE it drags record their param records into the step (`Context::step`) |
| `NOTE_NUDGE` (quantize) | `QuantizeRow` | note-row | P5-3d2a | **reversible by id** — one per row a turn reaches; a run of turns starts from its oldest notes (`ROW_NOTES` run, `restore_runs_except` for rows a turn no longer reaches); the humanize seeded |
| `NOTE_REPEAT_EDIT` | `RepeatNoteEdit` | note-row | P5-3d1, P5-3d3a | **reversible by id** — a run of turns on one row is one step (`SetRowNotes` carrying the turn); a turn back to where the run began cancels the step ; takes the held square as a `NoteSpan` and reads the clip's wrap |
| `NOTES_PASTE` / `PATTERN_PASTE` | `PasteNoteRow` (per-row) | note-row | P5-3d1 | **reversible by id** — into the step the paste gesture holds; borrows the clipboard row for the apply only |
| `NOTES_PASTE` (overwrite) | `ClearArea` / `ClearRowArea` | clip / note-row | P5-3d2a | **reversible by id** — the overwriting paste's clear, into the paste's step |
| `EUCLIDEAN_NUM_EVENTS_EDIT` | `SetEuclideanEvents` | note-row | P5-3d1 | **reversible by id** — a run of turns on one row is one step; a turn back cancels it |
| `NOTEROW_ROTATE` | (via `ShiftNoteRow`) | note-row | M2c | **covered** — `NOTEROW_ROTATE` is a dead ActionType (never created via getNewAction); the rotate gesture funnels through `ShiftNoteRow` (`rotateNoteRowHorizontally` → `NOTEROW_HORIZONTAL_SHIFT`). No separate Edit. |
| `NOTEROW_LENGTH_EDIT` | `SetNoteRowLength` | note-row | P5-3d1 | **reversible by id** — snapshot with length; lengthening into what the run trimmed undoes the run first (`resume_trimmed_run`); a run back cancels |
| `NOTEROW_HORIZONTAL_SHIFT` | `ShiftNoteRow` | note-row | P5-3d1 | **reversible by id** — inverse `ShiftNoteRow{-n}`, a run summed into one inverse; a run back cancels |
| `CLIP_LENGTH_INCREASE` / `CLIP_LENGTH_DECREASE` | `SetClipLength` / `SetAudioClipLength` | clip | P5-3d2b | **reversible by id** — inverse `ClipLengthState` (length, marker, trimmed rows' notes and own lengths); a shortening run gathers every row its turns reach; a lengthening resumes it (`apply_clip_length`) |
| `CLIP_CLEAR` | `ClearClip` / `ClearNoteRow` | clip / note-row | P5-3d2a | **reversible by id** — `ClearClip` (virtual `clip->clear`, instrument and audio): inverse `SetRowsNotes` of every row (an explicit empty one for an audio clip or an automation-only clear); automation, MPE and an audio sample record into the step |
| `CLIP_DELETE` | (none) | clip | — | **dead ActionType** — never created via getNewAction (only in the enum + name table). Clip deletion is recorded elsewhere; no Edit. |
| `CLIP_MULTIPLY` | `MultiplyClip` | clip | P5-3d1 | **reversible by id** — inverse `UnmultiplyClip` (the rows' notes, then the clip halved), whose own inverse re-doubles |
| `CLIP_HORIZONTAL_SHIFT` | `ShiftClip` | clip | P5-3d1 | **reversible by id** — inverse `ShiftClip{-n}` on the clip it names (never the current one); a run summed; a run back cancels |
| `PATTERN_PASTE` | (via `PasteNoteRow`) | note-row | M2d | **covered** — the paste gesture (both `NOTES_PASTE` and `PATTERN_PASTE` variants) funnels through the per-row `PasteNoteRow` above; no separate clip-level Edit. |
| `SWING_CHANGE` | `SetSwing` | song-global | M2d | **landed** — reifies PlaybackHandler::commandEditSwingAmount; a `ReversibleEdit`: apply() writes DOM `groove.swing_amount` and returns a SetSwing of the amount replaced; the dispatch opens the SWING_CHANGE step (joinable) and records it as a `ConsequenceEdit`, turns merging by `MergeKey::SWING` so undo returns to the swing before the first turn. No address (song-global). edit_undo_redo swing target (every song). |
| `TEMPO_CHANGE` | `SetParamValue` (value, M1c-S5) + `SetTempo` (grab-from-clip) | song-global | M2d | **landed** — the tempo-knob VALUE edit funnels via M1c-S5's SetParamValue on UNPATCHED_TEMPO (its setTimePerTimerTick→recordTempoChange covers the general undo path); the grab-tempo-from-clip structural gesture funnels via `SetTempo`, a `ReversibleEdit` (setTempoFromNumSamples; its inverse a `RestoreTempo`, which also resets the play position when it leaves 1000 BPM or more for below), recorded in its own TEMPO_CHANGE step as a `ConsequenceEdit`. edit_undo_redo fast-tempo target checks the reset. edit_undo_redo tempo target (every song). The bare `recordTempoChange` in setTimePerTimerTick is engine-internal undo-recording, not a UI gesture. |
| `CLIP_INSTANCE_EDIT` | `AddInstance`, `RemoveInstance`, `MoveInstance`, `ResizeInstance`, `SetInstanceClip`, `ShiftInstances` (`model/edits/instance_edits.h`) | arrangement, by `InstanceId` | P5-1a | **landed** — `ReversibleEdit`s; each names its instance by id and keeps it (a drag to another row too; an undo re-creates under the old id). The arranger's create, delete (`remove_instance_and_its_clip`: the instance, then its arrangement-only clip, one operation), lengthen and shorten, drag, change clip, white clip, insert and delete time and clear go through them. edit_undo_redo `instance_edits_target`, `instance_with_clip_target`, `arrangementTarget`; parity `a01-arranger-instances`. A take's instances go through the take's working copy (`model/channel/instance_copy.h`, committed before every job); its undo is these Edits too: the clear at its start through `remove_instance_and_its_clip`, a removal of each instance it added recorded at its end (P5-1b). The arranger holds its pressed and last-touched instance by id (P5-1c). The instances are the records' alone; the writes with no undo (a load, a clip deleted or its length followed, a session clip's removal merging its repeats, a unique clone, a track cleared or its instrument replaced, the session-to-arranger move) are `deluge::edits::writes` (P5-1d). |
| `ARRANGEMENT_TIME_EXPAND` / `ARRANGEMENT_TIME_CONTRACT` | `ExpandArrangementTime` / `ContractArrangementTime` | arrangement | M2f | pending |
| `ARRANGEMENT_CLEAR` | `ClearArrangement` | arrangement | M2f | pending |
| (kit row membership — no single ActionType) | `AddKitRow` / `RemoveKitRow` (+ `KitRowAddress`) | kit / drum | M2e | **landed (funnel; NON-UNDOABLE by design)** — reify the synchronous MIDI/GATE drum-add (`createDrumForAuditionedNoteRow` branch) and `deleteDrum`. **No Consequence added** (kit-row ops aren't undoable today; a new Consequence would grow the doomed Action/Consequence system — undo is deferred to the command/undo-tree substrate). The view keeps `deleteAllLogs`. edit_undo_redo kit-add/kit-remove apply-then-assert targets, 9 songs each. **Deferred:** async SOUND-drum add (loadInstrumentPresetUI), drum-replace sub-mode, delete-row-pad gesture, per-drum descriptors (drumName/MIDI-learn), and ALL undo. |
| (instrument swap — no single ActionType) | `SwapInstrument` | instrument | M2g | pending |
| `RECORD` | `RecordNoteOn` / `RecordNoteOff` (live notes), `SetClipLength` via `set_recorded_length` (instant stop, tempoless length) | note-row / clip | P5-3d3a | **reversible by id** on the interaction tier: inverse `RecordedNotes` (exact changes); the render tier's writes (auto-extend, finish, early notes) still record legacy consequences until P5-3d3b |
| `ARRANGEMENT_RECORD` | — (recorded input, reconcile path) | — | M4 | out of scope (not an Edit) |
| `MISC` | — (uncategorised catch-all) | — | — | n/a |

**Phase legend** (owner-aligned; each feeds an M3 owner flip): M2b note pilot · M2c notes complete ·
M2d clip structure · M2e kit/drum · M2f sample/audio-clip + arrangement · M2g sound/instrument ·
M2h Action view-state shed (independent). See the migration plan's M2 ladder.
