# Undo: the target architecture

Where undo is going, and what is still missing. The edit catalog (`edit_catalog.md`) lists which gestures are
reversible Edits today; the song topology doc (`song_topology.md`) says how recording reaches undo now.

## The shape

**The history belongs to the song's model, not to the screen.** One history per song. What is on the screen never
decides whether a change is recorded. A menu that edits makes Edits like any other gesture, so it opens steps of its own.

**A step is a transaction opened by the change's owner.**
- A gesture (a pad press, a knob turn, a menu edit) opens its step and closes it when the gesture ends. A run of one
  gesture's turns on one target is one step (`StepOpening`, merge keys).
- A take (a recording pass) owns one RECORD step from its start to its end. Everything the take writes goes there:
  - its start;
  - its notes and their ends;
  - its length changes;
  - what the render changed in it;
  - its finish.

  Undo of the take removes the take, as DAWs undo a recording pass as one entry. Other gestures made during the take
  (a knob in the sound editor, an edit to another clip) are steps of their own, interleaved by time.

**A take's step is addressed by the take, not by "the newest open RECORD step".**
- The drain (and a live note) records into the take's own step, whatever steps opened since.
- This is safe because a take's writes are frames (`edits::record_take_writes`): each pair holds the versions before
  and after it, and a frame's pair folds only into a pair it continues (`FoldRule::Continues`), so a take's pairs never
  take in what another step left in the row.
- Then a step can never take in the wrong take's changes: a launch's next take, a pad note after a launch, a finish
  noted after a close.

**What a take began is a take record (P5-5 L2-b).** A take's, an overdub's and playback's start, and a launch handed
from a clip to the one replacing it, are records of the song's take store (`project::TakeRecords`,
`src/project/takes.cppm`), never saved. A pass's records reach its step through the pass's records-behind run
(`model::pass_run`, made by `commands::History::begin_run_behind` on the interaction tier, ended by the drain that
closes the pass); `edits::apply_in_pass` commits into it from inside the take's commit, and the recorded lanes' commit
(`commitWorkingCopies`, through `edits::LaneCapture` on the run) commits the working copies' lane pairs into it. An
overdub's or linear take's listing is claimed there (`edits::ClaimListing`): its hand-in listed it unrecorded. On undo
and redo the store's follower (`edits::TakeFollower`) acts once every other record of the step is back, through the
actions the playback installs (`edits::TakeActions`, `playback/take_handler.cpp`): undone, it hands each launch back,
stops playback, stops each overdub (handing its launch to its output's other clip when it was on) and aborts each take;
redone, the other way round. A pair whose way back puts a lower serial back, or no record, is an undo
(`project::takes_back`). An aborted take whose record is all its step holds drops the step and puts the record's old
version back.

**Every record is by id and every inverse is model-shaped.** Inverses name clips, rows and lanes by id and hold values
shaped like the records they restore, never engine pointers. The render records nothing: it notes what it changed on a
channel, and the interaction tier records it by id where no gesture holds a step.

**With notes as records (plan B), the history is a log of model-record transactions grouped by owner.** The channel's
events become writes to the note records, and an undo applies a transaction's inverse writes.

**The engine follows records through the song's change feed (P5-5 F2).** A transaction's record changes reach the
engine as one `project::Change` (`change_feed.cppm`): the versions before and after of each store it wrote, and its
`Cause`. The song's `ChangeFeed` (`SongLive::feed`) delivers a change to one follower per store, in store order, and
skips a store the change did not write.
- **Who delivers.**
  - A committed write: `record_pairs()` and `follow_held_lanes()` as a step takes the transaction's pairs (every
    `commands::History` commit and visit reaches one), and
    `fold_into_newest` where it opens no step (a preview, or a history with no newest step), each with
    `Cause::Write`.
  - An undo or redo: `restore_and_follow`, after the restore's operation, with `Cause::Restore`.
- **Who follows.** `RecordFollowers` (`model/edits/record_followers.*`) brings the engine's copy of each store to what a
  restore put back. The take store's follower is `TakeFollower` (`model/edits/take_follower.*`, P5-5 L2-b). Today both
  act on `Cause::Restore` alone: a forward write still updates the engine's copy itself, at the write. Each lane moves
  its own forward follow-ups onto the feed as it converts its writes (the forward-mirror census), and `Cause` goes with
  the last one: then every change is followed the same way.
- **Writes the feed does not see yet.** An apply with no step (no transaction), a commit no step takes that breaks the
  history (`commands::NoStep::BreakHistory`), a recording's instance copy with no RECORD step, a structure write with
  no structure step, and a take's made or dropped rows (erased from the pairs before delivery). A lane moving a follow-up onto the feed adds the delivery there first.
- **Two hooks stay immediate.** `drum_structure.by_id.on_written` (a drum write, restore or erase projects the drum)
  and `on_rows_changed` (the row publication's marking) fire on every write, loads and unrecorded writes included.
  The feed would delay them to the transaction's end and miss writes made in none. They retire when every drum write
  and row write is transactional.
- **What a step keeps alive.** A step's versions retain what they name in the song's `StoreRetains`
  (`SongLive::retains`, `retains.cppm`): each drum a version names and each output of a track made or erased
  (`project::StepRetain`, held by `RecordPairs`). A drum or an output stays while any retain is on it; the last
  release calls the store's follower (`DrumHibernation`, `OutputPool`), which lets it go.

## Where it stands

- **Done:**
  - reversible Edits by id for the clip, note, param and recording gestures (the edit catalog);
  - exact-delta inverses for recording;
  - the render records nothing (P5-3d3b);
  - a take's RECORD step opens whatever is on the screen (P5-3d3b);
  - a step holds its clips by id: their view states and its current clip, restored around the revert by id; no undo
    record holds a `Clip*` (P5-3e1);
  - a clip's section and launch style are reversible Edits (P5-3e1);
  - a take's step is found by its recording pass (P5-3e2), below;
  - a lane's undo holds versions (P5-5 step 1a): a lane's nodes are a shared, immutable version (`LaneVersion`), and
    each lane record (a pair of `ParamLaneRecords`, a recorded param snapshot's `AutoParamState`) holds the version
    before and after rather than steps or a copy. Undo gives the lane its version back, refused where the lane no longer
    holds the version the record left it at; it allocates nothing. The owners' records follow (below); the render reads
    only publications (P5-5 1c-i: the topology published at each operation's end and at a song swap, lanes and bases
    before a player binds them -- since plan W8, lanes ride the song batch --, model payloads freed two render blocks
    after they are let go of), and a refresh that
    finds a track unchanged keeps its version, so an undo's restored version stays the one it restored;
  - owner records are versions found by id (P5-5 step 1b-i): an output's record, a drum's (with its instrument slot), an
    effect chain, each owner's baselines, the mapping table and a topology track each hold a shared payload
    (`Record`, `RecordStore`), which a write copies only while something else holds it. The engine finds its record by
    id (an output's and a drum's by their ids, a sound's slot by its `SlotAddress`, a chain by its `ChainAddress`)
    rather than holding a pointer into it. Every owner-record write says how the history holds it, in a
    `LaneWriteScope`: an edit, an undo, a recording's commit, a load, a fresh seed, a runtime-only write, or a change
    kept out of the history; the scene specs fail on one made in none;
  - owner edits undo by their records' versions (P5-5 step 1b-ii):
    - **Records of shared parts.** An output's record and a topology track are made of parts (`Part`, `PartArray`,
      `parts()`): a write copies the record and the part it changes, sharing the rest with the version a step holds.
    - **A step holds the versions either side.** An edit that says so (`ReversibleEdit::versioned()`) runs inside a
      transaction (`project::Transaction`), which notes each owner record (an output, an owner's baselines, a track)
      the first time it is written under `LaneWrite::Edit` or `LaneWrite::RecordingCommit`. The step keeps the record's
      version before and after (`RecordPairs`), folded into the step's newest pairs. A recording's take and the
      render's instance commit synthesize their track pairs at the commit. Folding keeps the oldest before and the
      newest after, so a write no step recorded that lands between two folded edits of one step goes back with the
      step's undo. The topology's refresh (`Topology::assign_lists`) gives every track a fresh version under `Load`,
      so consecutive steps seldom share a track's version and undo finds the record it left by value, not pointer.
      The budget counts what a pair holds once, when it is made or folded: its changed parts, and in full every
      list and map a record holds by value (a copy of the record copies them).
    - **Undo is per part.** Where the record still holds the version the step left (by pointer, else by value), undo
      puts the other back. Where a write no step holds has changed it since, undo merges part by part (`restore3`):
      the parts the step changed go back, the others keep what was written since. Undo is refused only where a part
      the step changed has itself changed since. A step's inverse sits beside its pairs for what no record holds: a
      recording's clip lists.
    - **Projection.** After a restore the engine re-reads its copies of the record (`Output::projectRecord`, a
      sound's slot, an effects binding, the baselines' follow), and a track's restored kit rows reach the kit through
      the reconciler. A removed row's drum stays hibernated while a step that changed its track's kit names its row
      in a version (`DrumHibernation::hold`), and goes with the last; a step that left the kit as it was cannot bring
      a row back, and holds none.
    - **Converted:** arrangement instances, kit rows, a mod knob's CC move and a Track Link turn's baseline, its lanes
      and its cables.
  - one capture over every record store, and setting writes undo by it (P5-5 step 2a):
    - **Stores by traits.** Each store the capture notes is a traits struct (`capture_store`: its key, its record, how
      to note, read and restore it), listed once in `CapturedStores`: an output's record, an owner's baselines, a
      topology track, a kit row's drum (with its instrument slot, in parts as an output's), the master effects chain
      and the mapping table. `CapturedVersions`, `Transaction`, `RecordStates` and `RecordPairs` walk the list, so
      a store joins by one traits struct and one entry. The engine's follow of a restored record is a second traits
      struct on the `src/deluge` side (`Follow<S>`): a drum re-projects its sound and slot (rebuilding its ranges only
      when they changed, with its samples loaded), the master chain its effects, the mapping table its non-knob
      targets.
    - **A step's pairs come from its transaction (P5-5 F1).** A `project::Transaction` over one model notes the
      version each record held before the transaction's first write of it; its pairs are what the step folds in. A
      writer reaches it through the `project::Recorder` it is passed (`recorder.h`): every write of a captured record
      takes the recorder or its store's sink (`Recorder::sink<S>(model)`), and `kUnrecorded` is the explicit word for a write no
      transaction notes (a load, a fresh seed, the project specs' tables). Nothing on the render tier notes a
      write: the render has no transaction, so it cannot record. The interaction tier's writers that have no transaction to
      hand (the engine's projection writers, deep in `src/deluge`) take `edits::recorder()` and `edits::sink<S>(model)`
      (`model/edits/write_recorder.h`), which read the slot an apply opens (`edits::RecordInto`, `RecordNothing`,
      the shields, `model/edits/recording.h`): one per tier, empty on the render. The slot is the way to a
      transaction for code not yet passed one, and goes as those writers take it as an argument.
    - **Records by address.** An effects binding finds its chain's record at each read (`EffectsBinding::Source`), so
      no engine object holds a pointer into a record a restore replaces.
    - **Recorded where an Edit is applied.** `edits::apply(ctx, edit, StepOpening)` opens or joins the step, runs any
      plain forward `Edit` in a transaction under `LaneWrite::Edit`, and records the transaction's pairs: whether an edit
      is undoable is the caller's choice of opening, and no Edit class changes for it. A plain `Edit`'s step opens
      after it is applied, and only when it changed a record a step holds: a write that changed nothing, or only what
      no step holds yet (a song, clip or note row setting), opens none and keeps what there is to redo. A run
      (`StepOpening::run`, a `RunKey`) joins only the newest step holding the same run.
    - **Every edit of a captured record is held.** A user's gesture opens its step (`model/edits/setting_step.h`:
      `setting_step(run)`, `kLearnStep`). A write no gesture made (a menu making the first range it edits, the
      recorder naming its row, a load naming its track, the render's queued table writes) is applied with no opening,
      and `edits::apply(ctx, edit)` folds what it replaced into the newest step (`fold_into_newest`): no held step finds
      its record changed behind it, which would make its undo refuse and strand every older step. An edit applied
      inside another edit's step is part of that one. The scene specs fail a file whose edits of a captured record no
      step or fold holds (`RECORD-EDIT-AUDIT`).
    - **Setting steps.** A setting, effect or source write is a `SETTING_EDIT` step wherever it is made: a menu's turn,
      a gold knob's push, the audio clip's select encoder. The writes of one setting in a row (`setting_run(id)`, by
      the setting's address and path) are one step, so ten detents undo at once; a menu's exit ends the run. Adding,
      deleting or recording into a range, a DX patch's turn, toggle or load, a CC's label and a knob's CC turn are
      steps too. Which page the gold knobs show (the knob
      mode, a chain's filter or mod FX page) is selection: it folds, so a push that changes a type and moves the page
      is one step. A MIDI learn or unlearn (a pad's or a knob's) is a step of its own wherever it is made, and one that
      changes nothing records none. BACK at the view undoes the newest of these as of any other step.
  - a track made or deleted is a step (P5-5 step 2b-i):
    - **The records are the list.** The topology's tracks and their order (`TrackOrderRecord`) are the only truth of
      the song's track membership and order. The track reconciler (`model::reconcile_tracks`, at each outermost
      `RecordOperation`'s end) is the only writer of `first_output` outside a file read, teardown and a replace's
      `TrackListHold` (which takes an output out and puts its replacement in while it holds the list, the records
      following before the hold ends): it relinks the list to the order, lists an output
      whose track was added (from the song's pool) and hands an output whose track was removed to the pool. A read
      seeds the records from the list it built, once (`seed_tracks_from_list`). A debug check freezes on a list that
      a path changed behind the records (E488) and on a track with no output (E489).
    - **One output pool.** `OutputPool` (`song.live.parked`) replaces the two hibernation lists: an output off the
      list waits there, newest first, with the spare MIDI instrument. A step whose track pairs have one side empty
      holds that track's output (`RecordPairs::hold_outputs`), and the budget counts it; the browser and the lister
      see only the outputs no step holds. An unheld output meets today's fate on its last release: an edited
      instrument stays parked, anything else is deleted (its session macros cleared, its records removed under
      `Load`), a kit's parked drums with it.
    - **Track Edits.** `CreateTrack` lists the output the pool holds under its id at a place in the order;
      `DeleteTrack` erases the track's empty instances, clears every recording-from naming it, and removes the
      track, refused while an instance plays a clip or for the song's last track. Both undo by versions
      (`TRACK_EDIT`). The arranger's new track and delete, the session's new clip on a new track and a grid copy
      onto one (one step for clip and track), and a gesture's delete of a track's last session clip (its
      `RemoveClip` and `DeleteTrack` in one `CLIP_DELETE` step) are steps. A reorder, a type change, a convert to
      audio and a preset replace write the list through the records but still clear the history (2b-ii).
  - a lane is a record of the lane store (P5-5 step 3c-i):
    - **Keyed by its address.** `project::ParamLaneRecords` is a capture store over the lanes inside the param
      managers: its key a `ParamAddress`, its record the lane's `DocAutoParam` (nodes as a shared version, clip offset).
      The project song notes a lane where it is resolved for writing (`Song::resolveParam`); the engine's own store
      reaches it through the bridge's lane access (`bridge::install_lane_access`: read, write, and the value playing
      when a frame notes it). A lane noted under `Edit` or `RecordingCommit` with no frame open is an edit no step
      holds, and the scene audits fail on it.
    - **One pair per lane per step.** A step's lane pairs are a record of their own in the step (`RecordPairs::
      set_lanes`), standing where its frame first recorded: older than the frame's other pairs, newer than records the
      frame made first (a kit row's expression set). A gesture opens its step's frame through `edits::LaneCapture`, a
      take's commit into its pass's step (else the newest). A lane's presence is part of its record (P5-5 step 3d,
      below).
    - **Refused on a clash.** Undo puts a lane back only where it still holds what the step left (its node-state id
      and value); a preset save shifts a kept set's pairs as it shifts the lanes (`RecordPairs::keep_values`).
    - **Every Edit's lanes are pairs (P5-5 step 3c-ii).** No Edit holds its own way back of a lane: a clear, a length
      change, a multiply, a shift, a nudge and a note move write their lanes through the node kernels' changed forms
      (`project::shift_changed` and the rest), each lane noted for the frame first (`edits::note_lane`). A `versioned()`
      edit's lanes and sets are its pairs alone (a clip's length and shift and a note move among them, P5-5 B-ii-b-ii:
      the clip's fields, its sample window and the rows it makes are records). The lanes of a melodic row a frame
      makes or drops stay with the row's pair, in one record that judges both before restoring either: an undo drops
      the row its lanes are on, a redo makes it before they go back, and a lane's restore makes a melodic row's
      expression set where the row holds none. An edit's lanes fold into the step's lane record only where nothing but record pairs
      stands newer; otherwise they make a newer lane record, so they go back before that inverse does. A take's extend is
      a frame's pair like any other, so the step reverts in plain pass order. A later edit's
      lanes that merge into an older inverse fold into the newest lane record standing newer than it that holds each.
  - lane and param-set edits undo by their pairs alone (P5-5 L3-a):
    - **Plain Edits.** A clip value turn (`SetClipValue`), a Track Link turn (`SetBaseline`) and a set's Reset Param
      Values (`ResetParamValues`) keep no way back of their own. Each notes what it writes: a route a turn makes or
      takes out notes the depth lanes of the set's cables as they stand, past the managers' shield; a route's clear
      notes each lane of the route's baseline; a reset notes every lane of its set, the song's own included (whose
      tempo goes back with the step's settings record). The step's lane pairs and the managers' pairs give them back.
    - **Refused where a set would hold too many routes.** An undo or redo that would leave a set past a voice's routes
      refuses whole with "too many patch cables" (`Follow<S>::fits`: the baselines' over the routes the step leaves,
      a manager's over the cables it takes back; `RecordPairs::refusal` reports the store's error). A set may go back
      to as full as it is now, and a set going back to the very list its pair holds always fits.
    - **A preset save past the int32 rails.** A save moves each step's baseline versions with the owner's
      (`RecordPairs::keep_baselines`, saturating); what a baseline cannot hold, the step's lanes of it take
      (`edits::hold_baseline_overflow`: a lane the step holds has its before's offset moved by the rest, one it does not
      is held as a pair from the lane so moved to the lane as it stands). A write since to such a lane refuses that
      undo.
    - **The expression set's presence is its manager's record.** An expression set made for a write
      (`edits::make_expression_set`) is written into its manager record's part (`engine_params[Expression]`) in the
      structure step, so the step's manager pair holds it; the managers' follower makes or drops the engine set as the
      part comes or goes (`bridge::follow_expression_set`). A set MPE input made, never bound to its record, is left.
    - **A write no step holds.** A control's clip value written with no step (`edits::apply_unheld`) runs in a
      transaction under `LaneWrite::Runtime` whose pairs are dropped: the history stays.
  - a lane's presence, a cable and a CC are versions (P5-5 step 3d):
    - **Presence is part of the record.** A lane its owner does not hold reads as no version
      (`ParamLaneRecords::live`), and a lane with no nodes at offset 0 is judged the same as an absent one
      (`plays_as_absent`). Restoring no version drops the lane where its owner can (a listed CC, `LaneAccess::drop`)
      and clears it where it cannot; restoring a version makes it first (`LaneAccess::make`).
    - **Structure writes run in the structure step.** A CC's add or move and a cable's add, removal, reroute, polarity
      and delete-at-zero run in `edits::in_structure_step` (`edits::cableEditInStep` for cables): each lane it makes,
      moves or drops is noted first (`Song::note_lane_as_is`) and held as a lane pair. A cable's list is its sound's
      manager pair, judged and restored as structure only (`FollowManager`); a CC's listing is its lane's presence,
      the managers shielded. Inside an edit under way the edit's frame notes the lanes and, past the shield a plain
      Edit puts on the managers (`project::NotedPastShields`), the managers, so one frame's pairs hold both, in the
      edit's step: its lane record stands older than the managers' pairs, so undo puts the list back before the lanes
      onto it. On redo the lane record goes first: a cable the step made comes back with its depth in its manager's
      version, and its lane pair, finding no cable, leaves it. A write that changes nothing opens no step.
    - **One kind of record.** Every undo record is a `ConsequenceEdit`: an Edit's inverse or record pairs.
  - notes live in the row record (P5-5 plan B-i): a clip row's notes are its record's (`DocNoteRow::notes`, a
    `project::NoteSequence`), one model note type (`project::Note`) throughout. The sequence is a spine of shared,
    sorted chunks of up to 64 notes (`project::ChunkedPosVector`), so a later version can share every chunk an edit
    leaves alone. The row's runtime object reads and writes its record's notes (`NoteRow::notes()`); a row bound to no
    record keeps its own until it is bound, and its notes move with the binding either way.
  - note rows are captured records (P5-5 plan B-ii-a): the capture's row store (`NoteRowRecords`, keyed by
    `NoteRowAddress`) notes a row at its first write, so every gesture's Edit is versioned and its step holds the
    rows it wrote as pairs. A version is a share of the row's notes (the spine copied, the chunks shared), so a pair
    costs the chunks the edit changed. The row's note defaults (`NoteDefaults`) are in its record and go back with
    its notes. A scale change holds nothing beside its pairs (P5-5 L3-c): the song's key is a record (`ScaleRecord`,
    restored before the clips' modes and their rows), a row it may merge away has its lanes noted first, so its pair
    and theirs make its expression set again, and each clip's scroll before it is the step's view.
    - **Per-note restore.** A row changed since the step goes back note by note (`restore3` over its notes): what the
      step changed returns, a note changed since in the same place is a clash, and a clash refuses the whole step
      before anything moves (`Action::revert_refusal`). The result is built from a share of the live row and swapped
      in whole.
    - **Presence.** A row's pair holds its presence: undo drops a row the step made and makes again, under its id, a
      row the step dropped. A melodic row is made back at its pitch, judged against the pitches the step's other rows
      leave. A kit row is made back at its clip's end, playing the drum its record names (none where its kit row has
      gone), and takes back the expression lanes its drum kept in the clip; its place is the clip's order's. A step's
      rows go back drops first, then the rows there, then the rows made.
    - **A kit clip's order (P5-5 LK-a).** A kit clip's rows are in no pitch order, so their order is a record of its
      own (`RowOrderRecords`, `deluge.project.row_order`: the clip's row ids in order, read from its rows), noted by
      every edit that adds, removes or moves a kit row and restored after the rows. The six kit-row edits
      (`AddNoteRow`, `RemoveNoteRow`, `MoveNoteRow`, `SetNoteRowKitRow`, `AdoptKitRowDrum`, `SetRowMute`) are record
      writes: their steps hold the rows' records and the order either side, and no inverse. A kit row made or dropped
      with its clip's order unnoted (the replace swap's copies, whose steps' inverses keep them whole) still has its
      pair dropped (`orders_rows_by_pitch`).
    - **Copies share (P5-5 plan B-iii-b-i).** A copy of a row's notes holds the same chunks, and a write to a chunk
      another holder shares copies it first: a version a step holds of a live row, a restore, and a clone's rows all
      share every chunk until one writes. The render writes no note row (a counted fault, `render_note_row_faults()`),
      so it never writes a shared chunk and never allocates for one.
    - **Published rows (P5-5 plan B-iii-b-ii-a).** The render plays a row only as its clip last published it, one
      batch per pass (`model::RowPublishing`, `docs/dev/song_topology.md`, "Published rows"), so a restore, an Edit
      and a take's frame write the row's record and notes with the render running (`ModelEdit::RowRecord`): a restore
      swaps a version in whole, and the render hears it with the next batch. An operation's topology snapshot and
      track table ride in the same batch (P5-5 plan B-iii-b-ii-b-i): a restore that adds or removes a track is heard
      whole, with its rows, from the block that takes the batch.
    - **Published settings (P5-5 plan W5).** The render reads the song's settings only as the pass's batch published
      them (`model/song/settings_publication.h`: the record's version, the input tick scale, the sync clip, the reverb
      sidechain's sync type), so a settings write, its undo and its redo swap the record's version with the render
      running (`ModelEdit::Settings`); the render hears it from the block that takes the batch. A render read of
      `Song::settings()` is a counted fault (`render_settings_read_faults()`, E492 on an alpha or beta image).
    - **Clip views (P5-5 plan W2).** The render reads a clip's loop length, section and launch style, and an audio
      clip's attack and voice priority, only from the clip's view (`model/clip/clip_view.h`): given when the clip is
      made, noted as made or listed, and replaced by the take of a batch that carries it; a value the render writes
      itself it keeps over an older batch's. A render read of `Clip::fields()` or `AudioClip::doc()` is a counted
      fault (`render_clip_field_read_faults()`, E495 on an alpha or beta image). The records' edits
      (`ModelEdit::ClipRecord`) still hold the render: it writes them on its tick (a take's length and section, a
      launch style, an overdub's basics, an audio clip it makes) until plan W4 moves those writes off it.
    - **Lanes (P5-5 plan W8).** The render plays a collection's lanes only as the last batch it took carried them
      (`modulation::LaneBatch`, `RowBatch::lanes`; `docs/dev/params.md`): a lane Edit, its undo and its redo build a
      snapshot at the operation's end that is held for the job's batch, handed over with the rows the same operations
      changed, and installed at the batch's take, so publishing a lane holds the render off no more. A collection keeps
      the snapshot the render plays (`played()`) and the newest built (`newest()`) apart; snapshots share unchanged
      lanes, each counted. An arrangement take's next repeat rides the batch, stamped with the repeat it was built
      for. A collection the batch does not carry (a song not yet current, a spare, a set a bind reaches first, the
      sample preview) is installed directly where the render's reach of it begins (`DirectInstall`).
    - **Row lists (P5-5 plans B-iii-b-ii-b-ii and B-iii-b-ii-c).** The render plays a melodic or kit clip's rows
      through its row players, from the published records alone, so an Edit or a restore that adds, drops or reorders
      such a clip's rows runs with the render live (`ModelEdit::RowListUnwalked`): the render hears the new list with
      the next batch. No kit row list holds the render, and neither does a kit-row Edit (`AddNoteRow`, `RemoveNoteRow`,
      `MoveNoteRow`, `SetNoteRowKitRow`, P5-5 LK-b): each opens `RecordOperation{song, RenderHold::None}`, whose end
      reconciles and stages with the render live. What still holds is narrow and engine-side: a removed row's stop
      and the drop of its player's sets, a drum's voices ending (`stop_drum`, a gesture's
      `drumWontBeRenderedForAWhile`), a stopped kit's arpeggiator resets, the expression set's move to a relinked
      row's new params box, and a new drum's sourcing and patching. A restore (undo, redo) still holds whole through
      its operation, and so do the kit-level writes (a kit's rows on its track record); the last render lane drops
      the restore's. A take's row list and its source's, a linearly recording clip's and an arrangement-only clip's
      still hold it off (`ModelEdit::RowList`), as does any row-list edit while the song records; a row deletion holds
      it only for the stop of the row's player (`InstrumentClip::deleteNoteRow`). `docs/dev/song_topology.md`, "Row
      players".
    - **What a track plays, from its records (P5-5 plan W6a-i).** Every value the render plays from a MIDI, CV or
      audio track and from a kit row (`model/topology/track_plays.h`: `OutputPlays`, `DrumPlays`) is built from the
      records alone (`plays_from_records`): a MIDI track's channel and MPE settings, a CV track's modes
      (`project::cv_play_modes`, the one rule the engine plays too), an audio track's input, mode and source, and a
      kit row's channel, note and arp settings (`ArpSettings`, apart from what the arp generates). Every kit row's
      record holds its arp: a decoded row's from its element (a new row's where it holds none), a row joining the song
      seeded from the arp its type constructs (`Song::adoptDrum`). An audio track monitors its source while it records
      it in a sampler or looper mode; the records say a source is monitored while any track does. A host audit
      (`audit_plays`) checks the records against the engine after every scene and at the end of every otherwise
      passing golden_vt_render run, the corpus runners' included (`PLAYS-RECORD-AUDIT <scenario>`): a value they would
      play otherwise, or a listed track or row with no record, fails it. Two sampler or looper tracks on one source,
      the claiming one letting go, differed (the engine's claim was the last claimant's) until W6a-ii, which plays the
      records' rule.
    - **The render plays the records (P5-5 plan W6a-ii).** The track table carries each track's and row's plays,
      built from the records; the render copies them at the take, the swap's promote and the direct publish
      (`apply_plays`), and reads only those copies. The setters write the record alone (the holder field while a load
      has not adopted the object yet); off the render, the accessors read the record. What still follows a record on
      the interaction tier is one function per value: `AudioOutput::followSource` (the source and its claim) and the
      kit-row arp's silence in its setting applier. A write is heard from the block that takes its pass's batch, and a
      kit row's arp restarts there when its preset, octave mode, note mode or chord type changes, an undo's included.
      A kit row's arp is the render's working object: what it generated is saved from it (`Drum::arpAsSaved`), and a
      record's generated values (a file's locked pattern) are taken when they change. The audit checks the records
      against what the engine holds off the render.
    - **Takes are frames (P5-5 plan B-iii-a).** A live note-on and note-off, a take's extend, its early notes and its
      finish (the trim, the move-out into the next overdub, the held notes' lengthen) are frames whose pairs the take's
      pass's RECORD step holds; the take holds no inverse of its own. A frame's pair folds into the step's pair of the
      same record only when it continues it (the older pair's after is the newer's before: by identity, else the
      store's `same`, else value equality); otherwise the remainder is a newer record, which reverts first.
  - a clip's fields are captured records (P5-5 plan B-ii-b-i): its name, play direction, clip values (MIDI program,
    bend ranges, arp), length, colour, launch style and section are one record, `DocClipFields` (`DocClip::fields`),
    which the capture's clip store (`ClipFieldRecords`, keyed by clip id) notes at its first write in a step.
    - **In place.** The live record stays in the clip's `DocClip`, so the render writes a take's length there with no
      lookup and no allocation, and never notes it (`Clip::write_fields` skips the render tier). A version is a copy of
      the record, never a share of the live one; a restore copies a version in under one guard.
    - **Order.** The store sits after the audio-clip records and before the note rows, so a clip's length is back
      before its rows are judged against it.
    - **The engine follows.** `Follow<ClipFieldRecords>::restored` makes the clip's engine copies match
      (`bridge::project_clip_fields`: name, direction, MIDI program, arp, bend ranges), runs the length's runtime
      follow-up where the length went back, and redraws a recoloured clip.
    - **Undoable.** Clip settings (the CLIP, CLIP_VALUES and CLIP_ARP groups) and colour are undoable: a setting write
      or a run of colour nudges of one clip is a setting step. `SetClipSection`, `SetClipLaunchStyle` and
      `MultiplyClip` are versioned, a run of section or launch-style turns still one step by its merge key; a scale
      change's colours and an audio take's name are the step's clip pairs.
    - **Kit rows.** `AddNoteRow` writes the clip's colour offset through `setColourOffset`, so its step's clip pair
      holds it.
- **No screen gate (P5-5 L3-b).** A step opens whatever UI is up: a write made with a menu, a browser or a context
  menu over the view records a step as any other write does, and a menu's own writes (a cable's strength and
  polarity, deleting a param's automation, velocity-to-level everywhere) are steps of their own. A cable's are the
  param change's (`model::cable_menu_step`), so the structure write that makes or takes out its route is the same
  step, and, as a strength turn does, they join a knob's param-change step still open; the others are setting or
  automation steps. A sound's knob page (`write_controls`) is selection, as a chain's page is: it folds into the
  newest step. `ActionLogger::may_open_step(type)` keeps four rules:
  - **No song:** no step opens.
  - **A song load:** from the old song's release to the load's end (`ActionLogger::set_song_loading`), no step opens,
    on either song, as main's empty UI stack refused one.
  - **A preview:** while a browser's preview is open, only its type opens (what it lands) and a recording's; any other
    write folds into the preview's step, so cancelling the preview puts it back too.
  - **Arrangement recording:** no step opens; the write is made all the same.
- **A take's step is its recording pass's, kept linear.**
  - `ActionLogger::step_for(type, StepOwner)` finds a step by its owner. A recording pass (`playback::RecordingPass`) is
    the only owner so far. The pass begins at record start, play start, record off and a launch's step end.
  - The render stamps each recording change and start with the pass it was noted in. Interaction-tier recorders use
    the current pass.
  - Every RECORD recorder records through `step_for`, so a change drained after the next pass began still reaches its
    own pass's step. A root-view change mid-take does not split the take; the step keeps the view it began in.
  - The history stays linear. `may_record_behind` lets a pass record into its step only while every newer step is a
    later pass's RECORD step. After any other gesture's step, the pass's next change opens a new step for the same
    pass. Plan B's delta inverses relax that one rule to "always", making a take one entry across gestures.
  - An earlier pass's step stays open behind a later pass's only until the drain has taken what was noted in it; the
    drain then closes it, so after an undo no old take's step is open as the newest.
  - The logger's rules for the newest step hold for a step found by owner: it ends the redo history, takes the view as
    its after-state only when newest, and the budget spares every open pass step. An aborted take's start-only step is
    dropped wherever later passes' steps put it.
- **Gesture runs are `commands::Run` handles**, converted site by site (lane R). A run's commits join its step while
  that step is the newest, takes more and the UI's joinable veto allows it; dropping the handle ends the run. A held
  track's moves are the first; the others are still "the newest step holding my run" (`join_same_scope_only`) until
  their sites convert.
- **Every legacy record is converted.** The tempo, the audio sample and the clip begin/overdub records are records'
  versions; `ConsequenceEdit` is the only consequence left.

## The history's API

`src/commands` (`deluge::commands`, `src/commands/README.md`) is the history's API: `History` commits a write's
`project::Transaction` as a step, or into a `Run`'s step, and undoes, redoes, reads the heads (`next_undo`,
`next_redo`), holds a `Visit` and clears. It holds no step kind and no gate.

- **The step store is a seam.** `History` runs over `commands::Steps`. Until the history keeps its own steps, the app's
  store is `model::LoggerSteps` (`src/deluge/model/action/logger_steps.h`) over the action logger, and
  `model::history()` is the app's history. A commit opens its step after the write; with no room, `NoStep` says whether
  the newest step takes the pairs, the pairs are put back, or the history breaks.
- **A step's kind is the frontend's, keyed by its `StepId`.** The caller says what a step is when it commits it
  (`model::StepLabel`: its type, and whether a menu made it). Once committed, the label is recorded against the
  returned id (`model::label_step`; the step's `Action::type` until the step views keep it).
- **The gates are the caller's.** `edits::apply(ctx, edit, StepLabel, run, no_step)` (`model/edits/commit.h`) lands
  the render's queued mapping writes first (a versioned edit's too, which `StepOpening` did not), then asks
  `ActionLogger::may_open_step` with the label before the write. The step holds every record the edit replaced, the
  param managers' included, as a `StepOpening` step does; a step the write only folds into keeps its own label. When it refuses, `NoStep::Refuse` writes nothing; a
  plain Edit otherwise folds into the newest step; a versioned edit applies unrecorded, and under `BreakHistory` the
  history breaks. The UI's step gates (`send_step_gates`) read the heads by id and find each one's view in the
  frontend's own record.
