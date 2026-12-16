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
- This is safe because a take's records are exact deltas (`RecordedNotes`, `ClipLengthState`): each entry holds its own
  values, so it does not depend on what other steps left in the row.
- Then a step can never take in the wrong take's changes: a launch's next take, a pad note after a launch, a finish
  noted after a close.

**Every record is by id and every inverse is model-shaped.** Inverses name clips, rows and lanes by id and hold values
shaped like the records they restore, never engine pointers. The render records nothing: it notes what it changed on a
channel, and the interaction tier records it by id where no gesture holds a step.

**With notes as records (plan B), the history is a log of model-record transactions grouped by owner.** The channel's
events become writes to the note records, and an undo applies a transaction's inverse writes.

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
    each lane record (`LaneRecord`, a recorded param snapshot's `AutoParamState`) holds the version before and after
    rather than steps or a copy. Undo gives the lane its version back, refused where the lane no longer holds the
    version the record left it at; it allocates nothing. The owners' records follow (below), the render's reads in 1c;
  - owner records are versions found by id (P5-5 step 1b-i): an output's record, a drum's (with its instrument slot), an
    effect chain, each owner's baselines, the mapping table and a topology track each hold a shared payload
    (`Record`, `RecordStore`), which a write copies only while something else holds it. The engine finds its record by
    id (an output's and a drum's by their ids, a sound's slot by its `SlotAddress`, a chain by its `ChainAddress`)
    rather than holding a pointer into it. Every owner-record write says how the history holds it, in a
    `LaneWriteScope`: an edit, an undo, a recording's commit, a load, a fresh seed, a runtime-only write, or a change
    kept out of the history; the scene specs fail on one made in none. Their undo by version pairs is step 1b-ii.
- **Still screen-gated:** every other step. `ActionLogger::getNewAction` refuses a step while a menu is the current UI,
  except for the note editors, the pattern loader, the scale list, recording, and an Edit made from a menu
  (`StepOpening::from_menu`, the clip-mode menu's). The rule protects against legacy menu
  edits that record nothing. It goes once every menu edit is an Edit.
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
- **Gesture runs are still "the newest step holding my run"** (`join_same_scope_only`). They move onto `step_for` with
  an owner of their own next.
- **Legacy records left:**
  - `ConsequenceParamChange` (MPE and knob automation until P5-4);
  - the tempo record;
  - the audio sample record (by id);
  - the clip begin/overdub records (by id).
