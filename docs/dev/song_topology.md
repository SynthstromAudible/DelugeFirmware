# Song topology — the north star (tracks, chains, kits, clips, learn)

Status: **north-star / end-state (living doc, 2026-10-16).** How a song's parts *should* relate: what a track,
an instrument, a kit, a clip and a learned control are, and which owns what. Decided with Kate from first
principles. It sits beside `project_model_north_star.md` (the model is the truth, the engine plays it) and the
domain-split program (engines are CLAP-shaped components); this doc is the shape of the model those two describe.
Individual plans are checked against it; it does not specify them.

---

## The thesis

> **Separate what makes the sound, what plays it, and who controls it.** A *track* owns a chain of devices that
> makes sound; a *clip* owns the notes and automation that play it, plus the values it overrides; one *mapping
> table* owns every learned control.

---

## Why: what today's objects conflate

- **`Output` is both track and instrument.** One object carries the track's identity (name, mixer, MIDI input)
  and the instrument's (preset, engine state, MIDI channel).
- **A clip carries instrument state.** Beside its notes it holds a full set of the instrument's param values,
  the arp's settings and the MIDI program.
- **A kit is a special output** whose rows are `Drum`s: each half an instrument (its sound, its arp) and half a
  kit row.
- **The arp has three homes:** the clip (melodic tracks), the drum (kit rows) and the kit clip (whole-kit arp).
- **MIDI learn is scattered** across clip, drum, instrument and section fields, beside the controller mappings.

---

## The target

```
Song
├── transport · groove · scale · arrangement
├── master chain · reverb
├── mapping table            source (cable, channel, note/CC) → target address, for every learned control
└── Track*
    ├── identity             name · colour · mixer
    ├── input routing        which cable and channel play it
    ├── chain                note devices → instrument → audio effects
    │                        └─ a kit's instrument is a Kit of KitRows;
    │                           each KitRow = name · input routing · its own full chain
    └── Clip*
        ├── notes            by pitch, or by row in a kit
        ├── automation       lanes addressing devices in the track's chain (kit rows' devices included)
        ├── playback         length · direction · launch style · colour · section · name
        └── clip values      a value layer: any device value resolves  clip value → track value
```

- **A track** is identity, input routing and a chain. It is not an instrument.
- **A chain** is note devices (arp, transpose, chord, scale filter…) → one instrument → audio effects (the host
  chain the domain split's P3 built).
- **An instrument** is one device at the L3 boundary: the Deluge synth, the sampler/clip player (live input is one
  of its modes), MIDI out, CV out. Its preset identity, engine state and MIDI channel are its own, not the
  track's.
- **A sound's routing** beyond its instrument (its send to the song's sidechain, its MIDI output) is its track's or
  kit row's, not the instrument's: `project::SoundRouting` on the slot it plays. The instrument's own effects after its
  voices are its `FxSection`, inside the instrument and not a host chain.
- **A kit** is a track whose instrument is a **`Kit`** of **`KitRow`s**. A kit routes each note to one row (a drum
  rack, not a rack of parallel chains: `Rack` stays free for chains that share an input), and each row is a full
  nested chain with its own name and input routing; a row's instrument may be any instrument. The whole-kit arp is a
  note device before the kit; a row's arp is a note device in its row.
- **A clip** is content: notes, automation and playback properties, plus **clip values**: a value layer over the
  track's devices. Any device value resolves clip value → track value. Deluge's "two clips of one synth sound
  different" is this layer. The per-clip params, per-clip arp and per-clip MIDI program are all it, not separate
  mechanisms. In the model it is `project::ClipValues` and the clip's arp record, in the clip's fields record
  (`DocClip::fields`, a `project::DocClipFields`) with its name, direction, length, colour, launch style and section.
- **The mapping table** is the only home of learned control. Knobs, clip mute, section launch, and a track's or
  kit row's note input are each an entry from a source to a target address: `project::MappingTable`, on the song.

## Rulings

- **Clip values stay** (Kate, 2026-10-16), generalised as the value layer above.
- **The arp is split by where its modulation lives.** A synth's arp stays inside the Deluge instrument: its rate
  and gate are patched params the mod matrix drives, and anything the patcher drives stays inside the instrument
  (as the Deluge synth does). MIDI and CV tracks and kits use a host note-device arp.
- **Kit rows are full chains**, not drum-only slots.
- **One mapping table** for all learn.

---

## How today's objects map

| Today | Target |
|---|---|
| `Output` (and `DocOutput`) | a track, plus its instrument device's state |
| `Drum` (and `DocDrum`) | a `KitRow` in a `Kit` |
| `Kit` | a track whose instrument is a `Kit` |
| `InstrumentClip::arpSettings` | clip values of the track's arp |
| `Drum::arpSettings` | the arp note device in a kit row |
| `InstrumentClip` MIDI program | clip values of the MIDI-out instrument |
| a clip's param manager values | clip values of the track's devices |
| `Instrument::midiInput`, `Drum::midiInput` | the track's or kit row's input routing, in the mapping table |
| clip/drum mute commands, section launch commands, `ControllerMapping` | the mapping table |
| `NoteRow` in a kit clip | the clip's notes for one kit row |

---

## The path

1. **Records at their target homes, on today's owners** (P3d-1c step 1). Each setting group (arp, MIDI program,
   input routing, names, directions, audio input…) is an owner-agnostic value type with its own settings table
   and codec, written by one path-addressed Edit. Today's owners stand in for the target ones: `DocOutput` for
   the track and its instrument device, `DocDrum` for the kit row, `DocClip` for the clip value layer, and the song
   for the mapping table. The engine stays as it is behind projections.
2. **The scenes bind to those records** (P3d-1c steps 2-4), and the legacy menus retire.
3. **The topology refactor** (the domain split's P5; `docs/superpowers/specs/2026-11-28-p5-topology-design.md`): new
   record types (Song, Track, Device, Kit, KitRow, Clip) designed against the target, and a reconciler that builds
   the render's runtime objects from them by id, container by container.

### Where it lives now

The song's topology — its tracks in order with their device kind, each kit's rows in order, the session and
arrangement-only clip lists, each clip's track, and each track's arrangement instances with their durable ids — is
`project::Topology` (`src/project/topology/`), held by `project::Song`. The arrangement's instances live only there:
`project::Track::instances` is their one store, written by the instance Edits and the model writes with no undo
(`deluge::edits::writes`, both in `model/edits/instance_edits.h`), and the load writes them as it resolves each
instance's clip, minting ids in output order, then by position. The session and arrangement-only clip lists live only
there too (see below). For the tracks the runtime still owns the list and the records mirror it:
`bridge::refresh_topology` rebuilds it at load and at each publish point after a structural change was marked
(`bridge::mark_topology_dirty`), carrying each track's instances over by its id and reading each held clip's track
from its output, since device replace and the arranger's drag of an audio instance still move a clip to another
output without an Edit. A track the re-read finds equal to the one the records hold keeps its version
(`Topology::assign_lists`), so a refresh copies no unchanged track and an undo's restored version stays the one it
restored; a reader of a track (a kit's rows through `model::kit_rows_record`, an instance writer that finds nothing to
change) copies nothing. The records name each payload by id in the older stores (`DocOutput`, `DocDrum`, `DocClip`)
until its container moves it in.

The clip lists are the records' (`Topology::session_clips`, `arrangement_only_clips` and `clips`), and the topology
mints clip ids (`Topology::mint_clip`; a loaded clip keeps its file's id, noted so the topology mints above it). They
are written in two ways (`model/clip/clip_writes.h`). An Edit's writes (`insert_session`, `insert_arrangement`,
`remove`, `move_session`, `to_arrangement_only`, `to_session`) change the records, and at the outermost end of the
write the clips stage (`model::reconcile_clips`, `model/clip/clip_reconciler.h`) makes the runtime `ClipArray`s follow:
a clip the records gained is taken from the song's unlisted clips or cloned from the source its Edit named (notes are
not records yet, so this is the one place a runtime clip is copied); a clip an Edit removed is stopped, taken out of the
lists, detached from its output with its links kept and kept unlisted; both lists take the records' order. The unlisted
clips (`model::UnlistedClips`, one per song, beside the drum hibernation) hold the clips the lists do not: those an Edit
removed, waiting for an undo, and those made with a recipe of their own (a unique clone, the arranger's new clip for an
empty instance, a take's clip, a pending overdub, a grid clip on its own track), still on their output, waiting to
be handed in. A made clip reaches the model by id
(`edits::hand_in`): kept unlisted under its own id, then added by an `AddClip`, the path an undo's re-add takes, so
the reconciler stays the only writer of the lists. Code that still changes a runtime list itself (a load,
`ensureAtLeastOneSessionClip`, the cull, and the gestures that make, drop or move a clip to another track) records what
it did after (`adopt`, `forget`, `adopt_all` at the end of a load), and the stage acts only after an Edit's write, so it
never sees a list such code is part way through changing. The script gate `clip-list-writes` holds those writers to a
shrinking count; no undo record holds a whole clip. Each record write ends in one entry point, `model::reconcile(Song&)`
(`model/topology/reconcile.h`), which runs the clips stage and then the kit stage.

A mark bumps a generation counter. Only an edit of order or contents marks: a reserve that only moves a list's
storage does not, since the interaction tier reserves on every pass.

The render's view of the topology is `model::TopologySnapshot` (`src/deluge/model/topology/`): the tracks in order,
each with its runtime output, plus both clip lists, all as runtime pointers. It holds no drums: a kit's drums are the
track table's (below). It is built from the records on the interaction tier (`build_topology_snapshot`) at the
outermost end of every `model::RecordOperation` (`bridge::stage_topology_at_operation_end`), which refreshes the
records from the runtime lists and rebases the lanes first, and at the pass end's refresh
(`bridge::refresh_topology_if_dirty`); `Song::addOutput` is such an operation. The snapshot built is held, not
published: the pass end stages it beside the pass's row batch, and the render takes the two together at the top of a
block (see "One batch per operation", below). Readers off the render read the newest snapshot (`model::newest_topology`:
held, else staged, else published) at once; the render reads the published one. An operation that ends on the render
builds nothing: it notes the change for the next pass (`render_operation_ends()` counts it in host builds). A displaced
snapshot goes to the engine's retire list so it outlives every block that read it. A build that fails is tried again at
the next publish point. Every `AudioEngine::retire` of a song, output, clip or drum takes the waiting batch first, then
withdraws or republishes the published snapshot without the object, so no snapshot outlives an object it names; a held
snapshot that names the object goes, one that does not stays the newest.

A song made current is published before the render sees it. Its loader, or the blank song's setup, builds the snapshot
and the track table into incoming slots (`bridge::publish_incoming`); the swap that makes the song current
(`doSongSwap`, `setupBlankSong`) promotes them with the render held off (`model::promote_incoming`), and the first
publish point after it takes the refresh the incoming publish made. A preloaded song that is destroyed unswapped drops
its incoming slots (`model::discard_incoming`). A swap that finds nothing incoming marks the topology changed, and host
builds count it (`swaps_unpublished`).

The model payloads a write lets go of (a record's version, a part) are freed once the render has begun two blocks since
(`AudioEngine::retireModel`, `processing/engines/model_retire.h`), each held by its own link, so a block that read a
published payload never sees it freed under it.

The render walks only the snapshot where it reads the output list: `Song::renderAudio`'s output loop (which offline
stem export renders through too), `updateReverbParams`, `killAllVoices`' audio sweep, the session tick's arp pass, the
player walks and the arrangement's position queries, all through `model::for_each_output`
(`src/deluge/model/topology/render_walk.h`). A walk takes the snapshot only when `model::render_topology` returns it:
it is that song's, it reflects every noted change, and it holds every output on the list. With none the render visits nothing:
it never walks the lists, and host builds count the walk as missing (`RenderWalkCounts::missing`), which fails the run
(`TOPOLOGY-MISSING`). The interaction tier, which owns the lists, walks them instead (a retire with no spare withdraws
the snapshot; a swap whose incoming publish failed has none), so ending playback or a recording still reaches every
track. Two walks stay on the lists: the arrangement's move of the play position
(`afterMoveToPos`), whose visits begin recordings that make clips, and `letGoOfSong`, which walks a retired song that
nothing changes. The launch and tick walks over clips stay on the lists, since their loops change those lists as they
go; they move with the clips.

In host builds, a shadow check holds it to the render's own lists at every block start
(`model::check_topology_shadow`). The check compares pointers and never follows one from the snapshot. It counts a
difference as a mismatch only when the latest generation has been published. A block with no snapshot, or with one
behind a noted change, is stale. `render_song` and `render_preset` report the counts, and fail on a mismatch, when no
block was compared, or on a long run of stale blocks. The golden harness fails any scenario on a mismatch.

The instances and each kit's rows are published apart from the snapshot, as `model::TrackTable`
(`model/topology/track_table.h`): each output's instances with their clips resolved, and each kit's drums in its rows'
order, beside each row's `KitRowId` (`TrackEntry::row_ids`; `TrackEntry::drum_of` finds a row's drum by its id).
Every write to the instances or to a kit's rows runs in a `model::RecordOperation`, which holds the render off and, at
its outermost end, makes each kit's drums follow its rows (below) and builds the table, held for the pass's batch as
the snapshot is. A kit clip's row edits (`AddNoteRow`, `RemoveNoteRow`, `MoveNoteRow`, `SetNoteRowKitRow`, LK-b) open
the unheld form, `RecordOperation{song, RenderHold::None}`: the render meets their rows only as published, and their
end's reconcile, topology stage and table stage run with it live, each engine write holding narrowly (a removed row's
stop, a drum's voices, the arpeggiators, a new drum's sourcing and patching). Inside a held operation the unheld form
is held with it, and the restore path (undo, redo) keeps its hold, as do the kit-level writes (a kit's rows on its
track record, which the render walks). Either way, the render plays the table it took with the last batch, and readers
off the render read the newest (`model::newest_tracks`). An operation spans the write only, never a clip's or output's
deletion (whose retire may wait on the render). A retire of a clip or output republishes the table at once, as does a
drum's when the table names the drum; a song's withdraws it; the pass end's refresh rebuilds it for the outputs the list
gained or lost. Every drum a table may name, of any kind, leaves through `AudioEngine::retire`, so no table outlives a
drum it names. The kit's render and its MIDI lookups (`Kit::getGateDrumForChannel`, `receivedPitchBendForKit`) read the
rows through `model::kit_rows_of`: on the render, the published table's (`model::published_rows`; a kit the table does
not hold has no rows there, counted by `kit_rows_missing`), on the interaction tier the kit's rows and pool.

Both tiers read the instances through `model::instances_of` and `model::for_each_track`
(`model/topology/render_instances.h`): a `model::InstanceList` over the table's track for the output. On the render
that is the only source: an output the table does not hold has no instances there, counted as missing. The
interaction tier reads an output the table does not hold yet, or a song with no table (one being loaded or saved while
another plays), over the output's records, each clip found as it is read. Arrangement playback reads them so: the tick walks tracks with their instances,
and the position queries (the instance playing at a position, where a clip will cut, whether it will loop, the moves
of the play position, an arrangement clip picked or ended at a position) read `instances_of`. The script gate
`render-instance-reads` keeps any file under `src/` from naming an output's instance list again. In host builds the
table is held to the records at every block start and every job end (`TRACK-TABLE agreed= mismatches=`: a mismatch
is a write that did not publish, and fails the run and the golden harness; the check covers the kits' rows, and every
clip row's drum against its link), every table read is compared with the records (`RS-TOPOLOGY-INSTANCES snapshot=
render= lists= mismatches=`), and the render songs that play an arrangement
fail if no render-tier read took the table (`RENDER_EXPECT_SNAPSHOT_INSTANCES=1`).

Each clip row's record (`project::DocNoteRow`) owns the row's notes (`notes`, a `project::NoteSequence` of shared
chunks, sorted by position) and carries a `NoteRowId`, minted by the song's `Topology` whenever a row is
bound (a load, a new row, a clone's copy), and not saved: an id names a row while the song is open. A kit clip's row
also links to its kit row, `kit_row`, the id of the drum it plays (`project::KitRowId`); the row's runtime object
writes the link whenever its drum changes (`NoteRow::sync_kit_row`). The file names a kit row's drum the same way, as
`drumId`, and the load finds the drum by that id (`Kit::drumWithId`); a row naming an id its kit lacks plays no drum.
Files that named the drum by its position (`drumIndex`) are converted by the upgrader's drum-ids pass
(`tools/deluge-upgrade/src/passes/drum_ids.rs`), which gives each drum an id first.

A kit's rows are records: a `project::Kit` of `KitRowId`s, each naming a `DocDrum` that holds the drum's kind, name,
preset path, arp (with what it generated: its locked sets and note pattern) and controls; the kit's selected drum is
`DocOutput::selected_drum`. Every kit has one. A kit on a track of a song's records has its track's
(`model::kit_record`, which also notes the song on the kit); any other kit holds its own (`Kit::own_rows()`): a preset
being read, a hibernating or replaced kit, a kit with no id. The record moves with the kit: a track's record takes the
kit's own rows the first time it sees the kit, and a kit taken off the song's list (hibernated, deleted, undone,
replaced) takes its rows back (`model::release_kit_rows`). `Kit::rows_view()` reads them wherever they are, creating
nothing. A drum gets its id from its song when it joins a kit, and a kit holds only drums with ids.

A kit's runtime drums are a pool, `model::DrumPool` (`model/instrument/drum_pool.h`), owned by the kit and keyed by id,
with no order of its own: the order is the rows record's. Readers walk `Kit::drums()`, each row's drum from the pool in
row order, re-reading the rows at each step (so a walk whose steps write the records goes on by place, and nothing is
allocated); `Kit::drum(id)`, `drum_at(index)`, `index_of(drum)` and `holds(drum)` answer one drum. A let-go or teardown,
which needs no order, walks `pool().unordered()`. The script gate `kit-drum-list` keeps any list from coming back: no
`firstDrum`, no `Drum::next`, and no file key naming a kit row's drum by its position.

For a kit on a track the rows are written only through the kit-row writes (`edits::writes::add_kit_row`,
`remove_kit_row`, `move_kit_row`, `set_note_row_kit_row`) and the Edits over them, and the pool follows: at the end of
each record write the reconciler (`model::reconcile_kit`, `model/instrument/kit_reconciler.h`) first detaches each drum
whose row is gone, then gives each row with no drum the drum kept for it, or one built from its record
(`model::build_drum`), makes the pool hold exactly the rows' drums, and points each clip row whose link names a drum it
does not hold at that drum, and a row still playing a detached drum at none. The pool of a kit on a track is written
only inside the reconciler (`Kit::relink_drums`); a kit holding its own rows writes them with its pool (`addDrum`,
`remove_from_pool`, the save's prune), and the script gate `kit-row-writes` holds those to a shrinking count. The load
still reads drums from the file and the reconciler links them; `drum-rebuild` holds every drum built from its record to
the drum the load read.

A clip row's drum is found by its link: on the interaction tier `InstrumentClip::getNoteRowForDrum` takes the row whose
`kit_row` names the drum. The render keeps its own view, the rows' cached `Drum*` (one word each, written as the link
changes and held to it by the track table's shadow at every block start and job end), since a link is written with the
render running.

Outside the engine's own row methods a clip row is named by its address, `project::NoteRowAddress` (its clip's id and
its own `NoteRowId`, for every row whatever drum it plays), and a kit lane by its `KitRowId`. Setting owners, Edits'
targets, the held step-edit region, the note editor's remembered rows, a preset load into a kit row and undo records
keep those, never a row's place, so they name the same row across an insert, a move or a drum change. The row bridge
(`model/project_bridge/row_stack.h`) is the one place an id becomes a note-row or drum stack: `address_of`, `row_at`
and `row_stack_at` for a row, `row_stack_of` for a row in hand, and `drum_stack_at` / `drum_stack_on` for a lane (its
row in the clip and the row's params, or the song's backup of a sound drum's with no row). Its stack return is
transitional, and goes with the engine methods that take a stack; the layer rule `note-row-stacks` counts the
stack-building calls outside the bridge and may only fall.

The kit is played by lane: `Kit::audition_on` / `audition_off` (a pad, a MIDI note, the arranger's audition) and
`note_on_pre_arp` / `note_off_pre_arp` (the shell host) take a `KitRowId`; a row's playback passes its own stack. The
kit arpeggiator holds each note by its lane; its code, the row's place in the kit's active clip that the arpeggiator
sorts and steps by, is derived. At every use (a note-on or note-off, the render's and the tick's step)
`Kit::rederive_arp` checks that each held note's row is still at its code, reading the rows' cached drums as the
render does, and when one is not it derives every code again from its lane, ends a note whose lane has no row and
re-sorts; no row writer knows the arpeggiator exists. A lane with no row in the active clip does not play, as on main.

A detached drum is not destroyed: `model::DrumHibernation` (one per song) keeps it whole, bound to its record with its
params' lanes kept in the model and its automation and mappings kept, so an undo that re-adds its row takes the same
drum back. It is let go of (record, its lanes, automation owner, mappings, then the drum retired) when nothing can re-add
its row:
the undo record that could is dropped unapplied, its kit is replaced or deleted, or the song goes. A save prunes drums
no row plays the same way.

The arranger names the instance under a held pad, and the one last touched, by `InstanceId`, found again in the
output's instances when it is needed. An insert, removal or move of another instance leaves the handle naming its
instance, so nothing moves an index along after a take inserts one.

`edit_undo_redo` checks, after every apply, undo and redo, that the published snapshot equals one rebuilt from the
runtime.

`render_song` and `render_preset` also report how the output walks went (`RS-TOPOLOGY-WALK snapshot= lists=
changed_mid_walk=`) and fail when no walk took the snapshot, or when a change to the lists was noted during a snapshot
walk (the walk would have missed it); the golden harness fails any scenario on the latter.

### Undo

An Edit that undoes by model data is a `ReversibleEdit` (`src/deluge/model/edits/reversible_edit.h`): its `apply`
returns its inverse, another `ReversibleEdit`, made from the state it replaced. The dispatch records that inverse in the
undo step as a `ConsequenceEdit`, the only kind of undo record, so a step undoes and redoes its records in exact
reverse order. Undoing a `ConsequenceEdit` applies its inverse and keeps the inverse that returns, which
redo then applies. Edits that merge into one step, such as successive swing turns, share a `MergeKey`, and the step
keeps the oldest inverse. The song's settings (tempo, swing, sync scaling, reverb) are a versioned record instead:
`SetSongSettings` steps hold its versions. The arrangement's instances are edited the same way (`model/edits/instance_edits.h`): each Edit names its instance by
`InstanceId` and keeps that id, a drag to another row and an undo's re-creation included. Ids are not saved; load mints
them in output order, then position.

A kit's rows and its clips' rows are edited the same way (`model/edits/kit_row_edits.h`): `AddKitRow`, `RemoveKitRow`,
`AddNoteRow`, `RemoveNoteRow`, `MoveNoteRow` and `SetNoteRowKitRow`, each naming its kit by its track, its clip by id
and its rows by id. A kit row's removal refreshes its record's arp state from the drum, and its inverse re-adds the row
at its place, under its id, from that record; the reconciler takes the hibernated drum back. A clip row's removal moves
the row (its notes and expression) into its inverse, its params going to the song's backup under its drum and clip,
where the re-added row finds them again. The records of a kit clip's rows (note changes, mutes, lengths, shifts,
the selected drum) find their row by its `NoteRowId`, so they survive rows moving. In the clip view, deleting a row or
the unused rows, reordering rows by audition pad or drag, flipping a row's drum and adding a MIDI or gate drum are each
one undo step (`ActionType::KIT_ROW_EDIT`; a drag records one per encoder detent). Adding a sound drum ends in a preset
load, which clears the history.

The clip lists are edited the same way (`model/edits/clip_edits.h`): `AddClip` (to either list: a clone of a clip, or
an unlisted clip under its id, an undo's re-add or a made clip handed in), `RemoveClip` (a session clip arrangement
instances play moves to the arrangement-only list, section 255; any other clip, of either list, leaves the model and is
kept unlisted), `MoveClip` and `ClipToSession`. Their inverses hold ids, places, sections and the session macro slots
that launched the clip, which an undo points at it again; an `AddClip` that is the undo of a removal lets go of the
unlisted clip when it is dropped unapplied, and counts it (its rows and notes) in the undo budget. Each makes room in the runtime list before it writes, and fails with nothing changed when
there is none. A clip brought back by undo returns stopped. In the session view the row
layout's clone, the delete of a clip whose track keeps another (that no arrangement instance plays and that is no
pending overdub), a clip
dragged up or down a row (one step per row) and the arranger's move of a clip to the session are each one undo step
(`ActionType::CLIP_EDIT`, `CLIP_DELETE`). So is the delete of a clip arrangement instances play: the merge of an
instance's back-to-back repeats (`RemoveInstance`, `ResizeInstance`), a unique clone handed in and pointed at by each
further instance (`SetInstanceClip`), then the `RemoveClip`. In the arranger, make unique (shift and an instance pad),
a new clip for an instance with none and the delete of an arrangement-only clip's last instance are each one
`CLIP_INSTANCE_EDIT` step of the same Edits. In the grid layout a copy onto its own track and a new clip in an existing
track hand their clip in, one `CLIP_EDIT` step each. A create, a type change, the delete of a track's last clip and the
grid's copy into another track or a new one make, drop or move to a track, and are not undoable until tracks are
edited by Edits.

The note Edits (`AddNote`, `RemoveNote`, `NudgeNote`, `PasteNoteRow`, `ClearNoteRow`, `SetEuclideanEvents`,
`RepeatNoteEdit`, `SetNoteRowLength`, `ShiftNoteRow`) name their row by `NoteRowAddress` and resolve it through the row
bridge's flat `RowTarget` (`model/project_bridge/row_target.h`), as a param resolves through `LaneTarget`; none borrows
a ModelStack or an undo step. A row's notes are its record's (`DocNoteRow`), so each is versioned: the step holds the
rows it wrote as pairs of versions, and undo puts back each row's notes note by note. A row a step made goes with its
undo. A scale change is versioned too, with no record of its own: the song's key (`ScaleRecord`), the rows' pitches, notes
and presence, and the automated lanes of the touched clips' rows are pairs (a merged-away row's lanes make its
expression set again once its pair makes the row), and each clip's scroll is the step's view, which every revert puts
back. A step whose rows trade pitches goes back drops first, then the rows there, then
the rows made, so a row made back finds its pitch freed. The engine's
note functions record nothing; the automation an Edit moves records into the step it reaches through `Context::step`. Turns of one row (euclidean, repeat, length, rotation) are one step per run:
the step joins only its own row's run (`StepOpening::join_same_scope_only`), a run's pairs keep each row's oldest version, and a
turn back to where the run began cancels the step. `MultiplyClip` and `ShiftClip` name their clip: undo acts on it,
never on the current clip.

The value gestures, row mute, quantize, the screen transpose and the clears are Edits too (P5-3d2a), with model-shaped
parameters: the view decides which notes and what change, and the Edit carries notes by row id and position, never an
engine change type or a screen width. `SetNoteParams` and `SetRowParams` (`model/edits/note_params.h`, the note-edit
service's contract) turn a note's or a row's value by detents: the probability latch, the iterance presets and the
fill wrap are model logic (`note_param_turn`, `row_param_turn`). A row change on a pitch with no row makes the row in
the same step, and its undo takes it away; the row's note defaults are in its record (`NoteDefaults`), so undo of a
row-wide value restores them with its notes by the row's pair. `SetNoteVelocities` is the velocity editor's; `SetRowMute` the mute pad's and a kit's learned mute;
`QuantizeRow` starts each turn of a run from the run's oldest notes, its humanize drawn from a seed so a turn is
reproducible; `MoveNotes` moves the transposed notes with their MPE, a row it makes gone with its undo; `ClearClip`,
`ClearArea` and `ClearRowArea` clear a clip, an overwriting paste's area, and a drum's area.

Pad entry and clip length are Edits too (P5-3d2b). `PlaceNote`, `RemoveNotes` and `SetNoteLength` implement the clip
grid's `NoteWrites` port and the clip view's pad presses; `classify_square` reads what a press reaches (a note's head,
a blurred square, a tail, an empty square) and writes nothing, and the view picks the write from it. `SetClipLength`
and `SetAudioClipLength` (an audio clip's marker and length together) are versioned: the step's pairs hold the
clip's length, the marker, and the rows a shortening trims or resets. A clip's shortening turns are one run whose
pairs keep every row's oldest version; a lengthening right after resumes it. Runtime reactions to an
Edit's write (a note placed while playing starting late, a clip's resync) are named follow-ups
(`model/edits/runtime_follow_ups.h`) the Edit calls after its write. Live recording's
interaction-tier writes are take frames (P5-5 B-iii-a): `edits::record_note_on` and `edits::record_note_end` write a
take's notes in a transaction (`edits::record_take_writes`) whose version pairs the take's pass's RECORD step
holds, so undo is right in whatever order a take's notes and its clip's length changes lie in the step; the instant
stop and a tempoless take's length are `SetClipLength` without a resync (`set_recorded_length`).

The render records no undo and writes no record of a take (P5-5 B-iii-a). It reports what happened on the
recording-changes channel (`model/channel/recording_changes.h`), a fixed table sized for one render block's worst case
that it allocates nothing for:
- the loop-end extend (`CLIP_EXTENDED`, the length the render reached);
- a finish (`TAKE_FINISHED`, with the overdub it finished into): the render marks the rows still auditioned
  (`NoteRow::lengthen_at_finish_`), and the drain trims, moves out and lengthens (`InstrumentClip::finish_take_notes`);
- a start's early notes (`NOTE_ADDED` on a row the clip has, `NOTE_DEFERRED` on a pitch it lacks);
- an audio take's sample, which the clip's holder has until the drain lands it;
- an aborted audio take.

A clip's newer extend replaces its pending one (a length is absolute), and a finish has room kept for it, so early
notes and extends cannot cost a take its finish. A finish lands the render's length first where the record's is behind
it, so a lost extend costs no notes; forgetting an aborted take's reports puts the render back on the record's length.
A finish made off the render (a tempoless take's) lands at once. A change whose write throws in the drain fails alone:
the history breaks, and the drain goes on. A report the full table cannot hold is a counted fault (`channel::recording_changes_lost()`): the note sounds, the
model misses it, the history breaks; the render never writes instead.

**The render's loop length.** The render keeps its own loop length for a playing clip (`Clip::playback_length_`): set
from the record when the clip starts or its record's length changes, grown by the render at an extend
(`Clip::extend_playback`). On the render `loopLength()` reads it; the UI, the edits and the save read the record, which
the drain writes from the extend's report (`Clip::land_extend`). An extend the record's length overtook (a length
write or an undo before the drain) is dropped: the render plays the record's length at once.

Each change, and each recording begun, carries the recording pass it was noted in (`playback::RecordingPass`). A
launch's step end begins the next pass (`playback::begin_pass()` in `Session::doLaunch`), as record start, play start
and record off do.

The interaction tier drains the channel where no gesture holds a step (`modulation::commit_take`). That is the commit
before every job, an undo or redo, a live note's or pad's entry before its row is found, and an interaction-tier start.
It drains after the take's values, pass by pass, earliest first: each pass's changes, then its recordings begun. Each
change's write is a frame of the take's whose pairs its pass's RECORD step holds (`ActionLogger::step_for`,
`edits::record_take_writes`); an arrangement take's writes record no undo. An arrangement take's end is reported too,
and the drain lands it (`Output::land_arrangement_end`): its last repeat taken back, its length quantized, its notes
trimmed. While the arrangement records a take, the drain keeps the take's next repeat of its source appended past each
row's length (`channel::top_up_take_repeats`, `model::AheadRepeat`), appended again when the source changes before the
render reaches it; at the loop end the render only grows the length into it, and a loop end with no repeat ahead
counts a late repeat (`channel::take_repeats_late()`). The undo itself drains first, so the take it
undoes holds everything the render reported.
A change drained after the next pass began, or after the next take recorded on the interaction tier, still lands in
its own pass's step, behind the later pass's. The drain then closes the steps of every pass before the current one:
nothing is left to note in them.

The render makes no row either. A note whose row the clip lacks (an early note on a new pitch, a moved note's row in
the next overdub) waits for the drain, which makes the row unrecorded and adds it; its sound already played from the
strike. A moved note's add is not recorded: the next overdub's own start undoes that clip.

The engine's legacy note and length records (`ConsequenceNoteArrayChange`, `ConsequenceNoteExistence`,
`ConsequenceClipLength`) are gone. A probe counts model-record writes on the render
(`util/render_model_writes.h`). The render writes no note row: each such write is a fault
(`render_note_row_faults()`), which fails a scene run and a render_song run (`RENDER-NOTE-WRITE`). One render write
of a record remains, which no step holds: a launch copies the finishing take's basics into its pending overdub
(`Clip::copyBasicsFrom`). An arrangement take row's own length grows at its loop end (`ROW_LENGTH`), counted, not a
record's notes.

An audio clip moves to another audio track by `SetClipTrack`: its records name the new track, and the clips stage moves
the runtime clip (`AudioClip::changeOutput`, which takes its params with it; the output it left picks another active
clip). The arranger's drag of an audio instance to another row is one `CLIP_INSTANCE_EDIT` step of `MoveInstance` then
`SetClipTrack`, so undo puts the instance and its clip back together; a clip with other instances on its row cannot be
dragged off it, since they would play a clip of another track. Audio-output navigation (SHIFT and the select encoder
in the audio clip's view) is one `CLIP_EDIT` step per turn. An instrument clip changes track only with its device
(P5-5).

A launch, solo, record-arm or disarm from outside the engine is a `playback::LaunchCommand` naming its clip by id,
which `Session::apply` carries out (P5-3e1). Launch state is the engine's runtime state, not model data, and no launch is
an undo step; the `launch-by-pointer` layer rule keeps gestures from writing it. A clip's section and launch style are
model data, changed by reversible Edits: a run of section turns on one clip is one step, and so is a run of the
clip-mode menu's moves on one clip.

A recording begun at a launch records its undo by id: the render notes the start on the channel
(`channel::note_recording_start`), and the commit before the next job (or an undo's, or at once on the interaction tier)
records it into its pass's RECORD step. A clip's start is a take record (`project::TakeRecords`, kind Take, by id). A
pending overdub's is one too (kind Overdub), and its existence its place pair, which the pass claims
(`edits::ClaimListing`). The take store's follower (`edits::TakeFollower`) acts on undo and redo once the step's other
records are back, through the actions the playback installs (`playback/take_handler.cpp`): it aborts a take and turns
its clip off, stops an overdub and turns its output's other clip back on, and on redo turns them on again. An overdub that makes an output to record on
makes a track, and breaks the history until P5-5.

An undo or redo publishes its lanes and topology once its walk over the step is done, before the playback mode
re-reads the song, and never part-way through the walk.

Every record reports its bytes. When a step closes and undo and redo together hold more than
`ActionLogger::kUndoBudgetBytes`, the oldest whole undo steps are dropped, never the newest; if that is not enough, the
redo list goes too. A deletion's record counts only itself, not the detached clip or output it keeps alive; a kit row's
re-add counts the hibernated drum it would let go of. A record that cannot be made marks the history broken, and the
whole history is dropped at the next point where no gesture holds a step (the next undo or redo, or the end of the job),
since a step missing a record would undo into a state that never existed.

### What the render produces while recording

One channel carries it to the model: render-owned working copies (`model/channel/working_copy_table.h`). The
interaction tier makes a copy of some model data, with room reserved, and installs it with the render held off; the
render finds it by handle, writes only the copy and marks it written; before every job the interaction tier commits
the written copies into the model, and it releases them once their take ends, freeing each through the engine's retire
list. Two kinds use it: a lane's automation while a take records it (`modulation/automation/working_copies`), and an
output's arrangement instances while a take records into the arrangement (`model/channel/instance_copy.h`).

So the render writes no arrangement instance, no clip list and no undo step while it records. A clip it makes (a clone
taking a session clip's recording over, an audio take's next take, a linear take's clip, a continuous-layering
overdub's next) is noted pending on the channel with the list and place it will take (`channel::note_made_clip`), in
no list; the render's own walks of the lists, `doLaunch`'s walks (those pending as the launch began, at their places),
the overdub look-ups, and the interaction tier's walks of the takes and of the lanes they play, visit the pending
clips after the lists (`channel::pending_made_clips`), and `Song::clipForId` finds them. The commit hands each one to
the model by id before the instances that play it (`channel::hand_in_made_clips`); one a gesture makes is handed in at
once. A pending overdub the render discards (playback ending) is noted for the commit to remove
(`channel::note_dropped_clip`): the render frees no clip. The render makes no overdub either: the interaction tier
keeps the next one staged on each pending continuous-layering overdub (`Song::restageOverdubSpares`, at every job's
end, as an audio take's spare), and the render takes it when that overdub begins recording. It begins and ends a take's
instances (a launch while the session records into the arrangement, an audio take's loop end, linear recording's start
and end) in the take's copy, and reads its own there; the commit before every job brings each into the store with the
instance Edits, so the arranger shows the take growing within a job. A take's undo is instance Edits by id: the clear at
its start removes instances before their clips, and its end records, in its step, a `RemoveClip` of each
arrangement-only clip it made and then a removal of each instance it added, so undo and redo keep clips and instances
valid both ways. Undoing a take also restores the song automation the take trimmed from its start. A linear take
records its own clip's addition and its instance in its RECORD step as the commit applies them.

## Param sets not being played (P5-4a1)

A param set not being played lives only in the model: its lanes stay at their tree key (`BackedParams` by (instrument
or drum, clip), `ClipParams` by clip), and every manager is bound to its key when it is made
(`model/project_bridge/param_tree.h`). Patch-cable records live in the model beside their depth lanes.

- **A clip leaving its owner** (a delete, an instrument change, a row losing its drum, a MIDI clip leaving a MIDI track)
  drops its manager's main collections (`bridge::park_params`); its expression set stays with the clip.
- **A clip joining an owner** takes its params in main's order (`bridge::take_parked`): its own parked lanes; else the
  owner's clipless set, moved in; else the first parked lanes of another of the owner's clips, moved to its key; else a
  clone of the favoured clip's or a sibling's manager. A manager is built from the model by `bridge::build_from_model`.
- **A track (or sound drum) with no clip** plays a manager it owns (`Output::clipless_params()`,
  `SoundDrum::clipless_params()`); left with no clip and no clipless set, it plays a view of its first parked lanes,
  which a clip attaching ends.
- **A clip gone for good** (`bridge::clip_destroyed`): each owner's lanes for it become the owner's clipless lanes,
  replacing any (the clip's replaces the none), without its expression; an audio clip's become its track's.
- **Sets read before an owner has a key** (a preset loaded for a clip) are held by the owner itself
  (`held_for_clips_`, `model/project_bridge/param_held.h`) until that clip takes them.
- An owner's death moves every listed clip's binding off its lanes before they go (`bridge::release_owner_lanes`).

No manager moves between owners: `stealParamCollectionsFrom` and the song-wide `ParamBackup` are gone, and the
`param-backup` layer rule holds them at zero. `ParamManager::receive` takes a manager made for this one (a default, a
preset's).

## Complete published sets (P5-4a2a)

Every set the render can play is published whole: each snapshot holds every lane's base beside the automated lanes, a
sound's cable snapshot holds its records and its compiled routing (shared with the set, `CompiledRouting`), and the
publish walk takes in the tracks' and sound drums' clipless sets and the sample preview's manager
(`docs/dev/params.md`, "How the render reaches a lane"). The players play from them (below), and the interaction
tier's played-value writes stop with the per-clip managers (P5-4a2c).

## Published rows (P5-5 plan B-iii-b-ii-a)

The render plays a clip's note rows only as the clip last published them, as it plays lanes and sets. A write to a
row's record or its notes marks the row (`song.live.rows.mark`, `model::RowPublishing`); a clip whose row list changes,
a clone and every clip handed in are marked whole. At the end of each pass, after the lanes, the marked clips' rows
are published as one batch: per clip, a table of its rows' records, each a version that shares its notes' chunks with
the model. The render takes the waiting batch at the top of its next block, before anything the block plays reads it,
and binds each row to its entry (`NoteRow::played_`); the table the batch displaced is retired on the interaction
tier. An incoming song publishes and takes its rows before it is swapped in (`RowPublishing::settle`).

### One batch per operation (P5-5 plan B-iii-b-ii-b-i)

The batch carries the pass's topology snapshot and track table too, when the pass or an operation in it changed them
(`RowBatch::topology_generation`, `RowBatch::tracks`). Both are staged in their own publication slots just before the
batch, and only the batch's take (`RowPublishing::take`, at the block top after `renderRetirementStep`, in the live
routine and in each of the stem export's offline blocks) moves them to current: a block sees an operation's rows, lists
and tracks together, or none of them. A part the take cannot install is counted (`batch_parts_declined()`, reported as
`BATCH-TAKE declined=` per scene, failing it) and noted as a change for the next pass to rebuild.

A pass whose last batch the render has not taken yet holds its changes back for the next pass (`passes_held_back()`),
as does a pass while another song's incoming snapshot or table waits for its swap. A direct publisher (a retire's
republish, a song's clear, a song swap's incoming stage, a table build that ran out of memory) first takes the waiting
batch with the render held off (`RowPublishing::settle_staged`), so nothing older than what it installs can be taken
after it. In host builds the shadow checks at a block's top skip while a newer part is held or staged
(`topology_behind_newest`, `tracks_behind_newest`).

Code both tiers run reads a row as its tier hears it (`NoteRow::heard_*`): the published record on the render, the
model's on the interaction tier. A read of a row's model record on the render is a counted fault
(`render_row_read_faults()`), reported per scene with its site and failing an `ALPHA_OR_BETA_VERSION` image (E485).
A row a clip has published nothing for yet plays nothing. A bound row keeps no copy of its record's fields; an unbound
one (being made, read from a file or let go of) holds them in a record of its own until it binds.

An edit reaches the render with its pass's batch. Where an edit asked for the clip's next events
(`InstrumentClip::expectEvent`) and changed its rows, the take finds them again from the new rows; a pass's take
repeats leave the clock's schedule alone. A take row that reaches its loop end grows on the render alone
(`NoteRow::extend_playback`): the drain lands the grown length in the record before it keeps the row's repeat ahead
(`land_take_length`), and the render plays the record's length again once it takes the batch carrying it.

Since the render reads none of them in place, a row's record and notes are edited with the render running
(`ModelEdit::RowRecord`, probe container `ROW_RECORD`). An edit of a clip's row list holds it off only while the
render walks that list ("Row players", below).

### Row players (P5-5 plans B-iii-b-ii-b-ii and B-iii-b-ii-c)

Each instrument clip owns a render-owned clip player (`players::ClipPlayer`, `InstrumentClip::player()`), which holds
one row player per published row (`players::RowPlayer`): the row's id, its record and entry in the table the render
took, and its play state (position, repeat count, the note it sounds); the clip player keeps the clip's probability
memory, which its rows share. The render's take rebinds them (`ClipPlayer::take_rows`): a player is found by its row's
id, a row the batch dropped has its sounding note ended and its player let go, and a row the batch made gets a player
in room its publish made, so a take allocates nothing. A row of a list the render walks gets its player when it is
bound (`InstrumentClip::claim_walked_row`), so the render plays it with its state from its first step; a row made
since the table the render took, which a seek or step passed over, seeks where the clip stands when a take first
finds it (`ClipPlayer::reseek_row`). A clip that is not its instrument's active clip has players too, so a pre-seek in the arrangement or
a take's clone handing back to its original (`ClipPlayer::resume_row_from_clone_at_y`) moves the rows of a clip
nothing plays yet. The interaction tier reads a row's play state as the render last observed it, by the row's id
(`players::row_play_view`), or, for a clip its instrument does not play or a row past those observed, from its player
with the render held; it reads and writes the players themselves only with the render held off (`ClipPlayer::find`,
`ClipPlayer::claim`, counted per scene as `ROW-PLAY-AUDIT reads_unheld=` and `unheld=`, and per song run as
`ROW-PLAY-UNHELD`; the `NoteRow&` overloads of `stop_row`, `resume_row`, `late_start` and `silently_resume` hold it
themselves).

The sequencing (`ClipPlayer::play_rows`, `seek_rows`, `advance_rows`, `resume_rows`, `stop_rows`) plays a melodic or
kit clip's rows from their published records alone (`players::PlayedRow`): the render reads no such row list. A take's
rows and its source's, a linearly recording clip's and an arrangement-only clip's while the arrangement records are
still walked in the model (`players::render_walks_rows`), until L5's W8.

A kit row plays through its row player alone (B-iii-b-ii-c). The player names its row's drum (the published track
table's, by the row's kit row: found again when a table is published or promoted outside a batch, `ClipPlayer::take_drums`,
and with a table its batch carries for each kit clip whose kit's rows the table changes) and its params: a row's param manager lives in a box of its own in SDRAM
(`model::RowParams`, `NoteRow::params()`), which the row holds through a handle no row-list edit moves, so the box keeps
its address while rows are inserted, erased or reordered around it. The box rides the row's table entry
(`ClipRows::Entry::params`, with a MIDI or gate drum row's arp set as `Entry::arp`), and a deleted row's box waits in its
song's publishing until the render has taken a batch past it (`RowPublishing::retire_params`, reclaimed with the sets).
A row given another drum while a table names its box (`NoteRow::setDrum`) takes a new box: the old one's lanes park in
the model (`bridge::park_lanes`), its sets stay whole for the render but are gone (their player lets go of them, and no
bind takes them again: `ParamCollection::gone()`), the row's expression set moves to the new box, and the old box is
retired whole. The render reads the old box until it takes the next batch, which names the new one (the swap marks the
row's clip for it, whoever relinks). The new drum's sourcing (another row's sets) and its patching hold the render. A
box no table names yet is rebuilt in place, and with no room for a new box the rebuild runs held
(`row_params_swap_fallbacks`). A kit row an Edit gives a drum's (drum, clip) slot takes it clean: the expression lanes
the slot kept for a removed row go in that Edit's step, once the row is made (`bridge::clear_kept_expression`), unless
another row of the clip plays the drum, so an undo that makes a row again hands it only lanes that were its own.
On the render a kit row is named by its slot, its player's place in the clip's player (`ClipPlayer::slot_of`): its
stacks carry the slot as their row id and no model row, and the model-stack getters read the slot's play state
(`ClipPlayer::slot_play`). A sound drum renders, binds and seeks through its player (`Kit::played_params`,
`ClipPlayer::row_player_of(const Drum&)`, `ClipPlayer::seek_kit_params`); the kit arp's codes are slots on the render
and row-list places off it, each held note keeping its lane so either tier re-codes it at its next use
(`Kit::arp_code_of`, `Kit::rederive_arp`). A kit row the take drops ends its sounding note on its drum, which outlives
the take (it leaves the kit through the retire queue). A kit row's place is no record's, so a row move marks its clip
for the next pass (`MoveNoteRow`). A render call of `InstrumentClip::getNoteRowForDrum` on a list it does not walk is a
counted fault and finds nothing.
Each row list carries a walk flag (`NoteRowVector::render_walks()`), which the publish pass keeps
(`InstrumentClip::sync_row_list_walk`, `RowPublishing::point_heard`): walked for those lists and for a clip that has
handed the render no table yet. While a list is not walked, its inserts, erases, reorders and its rows' record
handovers run with the render live (`ModelEdit::RowListUnwalked`, probe container `ROW_LIST`); while it is walked, or
while the song records (`deluge_model_row_lists_walked`), they hold it off (`ModelEdit::RowList`). The interaction tier
points such a list's rows at the table the render plays (`point_rows`), not the take. A seek of such a clip on the render
(`setPos`, `setPosForParamManagers`, `reGetParameterAutomation`) moves its rows' sets through the instrument's row
blocks (`ActiveClipSets::seek_rows_of`), not the rows' managers. The two seeks differ in one order: a walked list's
managers seek before the rows with their own positions do (`ClipPlayer::seek_rows`), so a reversed or pingpong
independent row's automation seeks with the direction the row had, as on next, while the row blocks seek after them,
with the direction the row now has.

A row's expression set rides its table entry (`ClipRows::Entry::expression`), so the instrument binds its row blocks
from the players, by row id. A deleted row's set is marked gone with the render held for that alone, then waits in its
song's publishing, linked through itself (`ParamCollection::RetireLink`), until the render has taken a batch past it
(`model::retire_row_set`, `RowPublishing::reclaim_sets`): retiring allocates nothing, and runs from SRAM, since a
manager's destructor, which the render reaches, calls it. The publishing is the one whose table named the set
(`ParamCollection::tabled_by`), not the current song's, so a set of a song armed but not yet swapped in waits for that
song's batches; where that publishing has gone with its song, every table it handed over went too, and the set is
freed at once (`RowPublishing::is_live`). Only the interaction tier retires: a set a live publishing may name is never
freed elsewhere (E493). In host builds a render reach into a list it does not walk
is a counted fault (`render_row_list_read()`), reported per scene as `RENDER-ROW-LIST-READ` and failing the scene.

## The players (P5-4a2b1b, P5-4a2b2a, P5-4a2b2b1, P5-4a2b2b2, P5-4a2c1, P5-4a2c2a)

The render plays each sound-family instance — a synth, each sound drum, a kit's own chain, an audio track, the song's
own chain (the master) — from a player bound to the published sets its instance plays (`docs/dev/params.md`, "The players"): the executor, owning
only ephemeral state (cursors, overrides, the latch), its values derived from the published model; a set no player
plays has none of that state and shows its model. One switch routine,
`Output::bindPlayer()`, binds it where an output's clip changes; what the snapshot does not carry reaches it by
command; the value shown and an edit's old value are its. It steps and schedules itself, writes the recording's
drift-back and dispatches the Sound's reactions. Each instrument's clip player plays what its active clip holds outside
the sound family (the clip's and its rows' expression, a MIDI clip's CCs, a MIDI or CV clip's arp, a MIDI or gate drum
row's arp), so no manager steps or ticks anything on the render. Each reaction has one owner: what changes the sound runs through the players' reaction code (a set no player plays
too), what the interface shows comes from the model's lane change (`model::onLaneChanged`); the managers' notifies are
gone. Players bind on events (a row or set change announced,
a publish), not by walking every row each block. The binding is shaped
`Bound{track, clip}` and holds published-set handles, so P5-4b's track-plus-clip resolution and P5-4a2c's table of
published sets do not change the player.

## Open

- **Gesture runs by owner**: a run of turns still finds its step as the newest step holding its run
  (`join_same_scope_only`); it moves onto `ActionLogger::step_for` with an owner of its own, beside the recording pass
  (`undo_architecture.md`).
- **Launch commands queued to the render** (P5-4): `Session::apply` runs a `LaunchCommand` on the interaction tier,
  resolving its clip with `clipForId`. P5-4 queues the commands to the render, which resolves ids through its own index.
  Still writing launch state outside `Session`: a new clip's in `session_edits.cpp`, the arranger's
  (`arranger_view.cpp`) and the stem export's own play control.
- **P5-3's moved items:**
  - the clip → track mirror and the track-crossing list writers: P5-5;
  - the launch path's row walks and the engine's editing helpers on the `note-row-stacks` ratchet: P5-4;
  - the views' row stacks: the view branches (`feat/clip-note-edits`, `feat/root-automation`).
- **The render's allowed model writes** (P5-4). The render still writes these, until the engine's running state is
  apart from the model's:
  - a take's extended length;
  - an overdub's basics copied at a launch (`copyBasicsFrom`);
  - an arrangement take's clip, rows and ids.

  These render writes are not instrumented yet:
  - an arrangement take's `setSection` as its clip begins;
  - an audio take's name and sample sync at its finish;
  - `songViewYScroll` when the render takes a staged overdub;
  - `earlyNotes.clear()` freeing on the render.
- **Runtime follow-ups into the clip stage** (P5): `runtime::note_placed` and `runtime::clip_length_changed` are called
  by the Edits after their writes; the reconciler's clip stage takes them.

- **The clip → track mirror** (`refresh_topology` reads each clip's track from its output) goes once P5-5 makes the
  last moves outside Edits into Edits: device replace, preset navigation, the overdub that clones its output. Device
  replace is to be a track-device Edit, not `SetClipTrack` over a track's clips: in the target model a clip changes
  track only when the user moves it.

- **The render stages, never makes** (P5-3b2's follow-up): an instrument take's clip is still cloned on the render;
  staged spares for takes, as overdubs and audio takes have, end the last clip the render makes.
- **A take's start is a take record, launch state is not**: launch state is runtime state, so undo reacts to a take
  record (`edits::TakeFollower`) and never restores launch state as data.
- **`random()` draws the render's noise** (TODO.md): a clip's colour still shifts the audio's noise stream, as the arp
  pattern did until it got a generator of its own.

Settled: every track has a host mixer after its chain (a synth's patched post-FX volume and pan stay the synth's own);
a melodic clip's pitch rows keep their own values.

- Stutter's place on a synth track (song-owned, but rendered mid-chain today; see the domain split's P3d notes).
