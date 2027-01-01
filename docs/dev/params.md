# Params: the descriptor model

How a plugin (the Deluge instrument, an effect) describes its params, and what a host may do with them. The legacy
q31 instrument and any later instrument publish through the same model; only the plugin knows its stored words.

## Identity

A param is a `plugin::ParamId` in its plugin's table: `instruments::classic::params::kParams` (`deluge.instruments.classic.params`) for a
sound, `host::chains::kParams` (`src/host/chains/params.h`) for the song, a kit's affect-entire and
an audio track. Ids are pinned forever by the tables' specs. The runtime's own numbering (the `params::` enums, a
collection `Kind` and index) maps to ids through `model/project_bridge/param_ids.cpp`, and
`params::paramInfoFor(kind, index)` returns a runtime param's row.

Only the runtime and the bridge hold that numbering: the instrument's tables (`instruments/classic`), the runtime's
collections (`modulation/`) and the model stack's storage kind (`model/model_stack.h`), the host chain's own map
(`host/chains/params.h`), the bridge (`model/project_bridge/`), the Sound and effects runtime's own reads and the
synth's param planes. The `no-param-kind-outside-runtime` count (`scripts/check_layer_rules.py`) holds every other file
to its number of runtime-numbered names, and may only fall; `src/ui` holds none.

## Identity in the host

The host names a param without its owner as a `project::ParamTarget{ParamSpace space; plugin::ParamId id}`
(`src/project/param_address.h`; `ParamAddress::target()` drops an address's owner). In ENGINE space the id is in
the owner's plugin table, a sound's cable depth being the instrument's depth id (`instruments/classic/cables.h`); a
MIDI_CC id is the CC number, an EXPRESSION id the MPE dimension. Ids are per plugin (116 is portamento in the
instrument's table and mod FX rate in the global effectable's), so a target is read only together with its owner's
`project::OwnerPlugin`, which the code reading it knows from its owner (a sound is the instrument; a global effectable,
the song, a kit's affect-entire or an audio clip, is the global effectable).

`bridge::runtimeParamOf(owner, target)` and `bridge::targetOf(owner, kind, index)` (`model/project_bridge/param_ids.h`)
map a target to and from the runtime's collection kind and index, a cable's index being its packed word. They are the
one way between the two numberings; until the model stack is retired, the views turn a target into a lane through it
(the automation view's `laneFor`).

What names params by target:

- the pad-grid shortcuts and the automation view's param orders (`modulation/params/param_targets.h`);
- MIDI follow's maps (`ui::controls::FollowTables`), with `MidiFollow::ccOf(owner, target)` for the CC that follows a
  param, and the performance view's params, layout and shortcuts (the host chain's `ParamId`s);
- mod knobs (`ModKnob::target`, a `modulation::KnobTarget`; `knobWord` and `knobTargetOf` convert it to and from
  the descriptor word the files and the model stack use), learned MIDI knobs (an `OwnerParamTarget` in the song's
  mapping table), the global effectable's default knob layout, and what a learning menu teaches a knob
  (`getLearningThing()`);
- the cable set and the patch-cable menus, by `instruments::classic::patch::CableTarget` word.

A clip's and the song's automation selection is `selectedParam`, a `std::optional<project::PluginParam>`: a kit's
selection carries its plugin because it decides Affect Entire. The files keep the runtime pair in their
`lastSelectedParamKind` and `lastSelectedParamID` attributes, read through `bridge::clipSelectionOfFile` and
`songSelectionOfFile` and written through `bridge::selectionPairOf` (`model/project_bridge/param_selection.h`). A MIDI
clip's CC is a MIDI_CC target and saves as kind MIDI; an older file's CC (kind none, or the kind an expression left
behind, with an id past the expression dimensions) loads as that CC.

The model's own API names params by address: `bridge::lane_exact` and `lane_for_write` turn a `ParamAddress` into the
engine lane (`LaneTarget`). The edits name instrument or chain ids, and ask `bridge::isCableCollection` whether a store is a sound's cables. A runtime
read outside the runtime's own files names the id and reads the set at `bridge::patchedIndex` or `unpatchedIndex`
(`model/project_bridge/param_reads.h`). The legacy views keep their `(kind, index)` plumbing and cross at their edges:
the automation view reads the selection's runtime pair through `bridge::runtimePairOf` and turns a pair back into a
param through `bridge::pluginParamOf`.

The UI names a param as a `project::PluginParam` (`src/project/owner_plugin.h`): its owner's plugin and its target. A
menu item's `ParamRef` is its table and id; a gold knob's turn, the popup and MIDI follow carry the plugin param, the
knobs taking the plugin from their focus (`ui::controls::owner_plugin_of`). What the UI shows a param by comes from its
plugin and id: `ui/scenes/bind/param_facts.h` (its row, and whether it is a cable, patched, bipolar, the stutter rate or
the arpeggiator's rhythm) and `l10n`'s plugin-keyed names. Where the app hands a plugin param to the legacy views, it turns it into the runtime pair through
`bridge::runtimeParamOf`; the automation view's selection takes the plugin param as it is.

param_target_check round-trips every runtime param of both plugins and every cable word through the bridge, and holds
each of these tables to its recorded runtime cells
(`tests/integration/scenarios/drivers/param_target_tables_reference.h`), and MIDIFollow.XML to the bytes it was written
as.

## Edits and undo by address

A param Edit (`SetParamValue`, `DeleteLaneAutomation`, `PasteParamAutomation`, `RecordExpressionValue`;
`model/edits/`) is built from a `project::ParamAddress` alone, and finds its param below the Edit, through the bridge in
`model/project_bridge/param_stack.h`, as its `SetParamValue::Resolve` says:

- READ (`lane_at`): the param as it stands; an address that names nothing is refused.
- WRITE (`lane_for_write`): as a gold knob writes it: what it turns is made (a cable, a MIDI CC or expression lane),
  the take is written while the arrangement records the clip, and the owner is marked edited.
- EXACT (`lane_exact`): exactly what the address names, never following a take; a lane is made, a cable is not.
  A caller that already holds an engine stack for its own reads passes that stack's address
  (`edits::addressFor`) with EXACT, so the Edit reaches the lane the stack names.

A setup write (`SetParamValue::Write::SETUP`) sets the value alone, with no undo step and no automation: the defaults
the slicer and the sample browser set up for the user.

Every lane has an address. The owners are the song; a clip (an audio clip, a MIDI or CV clip's CC and expression
lanes); an instrument (a synth or a kit) or a drum of any type, with the clip whose params they are; and, with no clip,
an instrument's or a sound drum's own params, which an arranger row edits. `edits::ownerAddressFor` names the owner of
an engine stack; edit_undo_redo checks over the corpus that the exact lookup of every lane's address finds the lane its
stack named.

Undo records the address. A lane is a record of the lane store (`project::ParamLaneRecords`), keyed by its address:
the project song notes a lane where it is resolved for writing (`Song::resolveParam`, and the engine's own store through
the bridge's lane access, `bridge::install_lane_access`), and the frame a step opens (`edits::apply`'s,
`edits::LaneCapture`'s) takes one before/after pair per lane into the step's lane record. Undo puts a lane back only
where it still holds what the step left; a preset save shifts each pair of a kept set's lanes as it shifts the lane
(`RecordPairs::keep_values`). No Edit holds its own way back of a lane: the node kernels' changed forms
(`project::shift_changed` and the rest) say whether a lane changed, and the step's pairs hold it. A cable topology
edit runs in the structure step (`edits::cableEditInStep`): the sound's manager pair holds its cable list, and each
depth lane it makes, moves or drops is a pair of the step's lane record (see "Model-first cables" below). No Edit and no undo record holds an engine stack; what
still builds a stack beside an edit is listed under "Lane work off stacks" below.

## Base and played value

A lane's base (its clip value: `project::clip_value` over its owner's baseline, written only through
`project::set_base`) is the model's: what the param plays where it has no automation, and what a file saves. Its played value is a player's: the lane at the playhead,
interpolated, latched or overridden (`players::shownValue` reads it, or the model where no player plays the set). How a
lane is played is one kernel, `project/lane_play.h`: a `PlayState` (the played value, the interpolation, the override
or latch) stepped over a `LaneView` with a `Context` (position, loop length, direction, the sample time and the
recording facts) — `seek`, `grab`, `step` (which, while recording, writes the drift-back into the lane's working copy),
`tick_samples`, `tick_ticks` and the override calls. It reaches no collection and notifies nothing; the players hold
the `PlayState`s and call it.

`AutoParam` holds no state (P5-4a2c2b): it is the node operations on a lane the owner resolves, and
`setBase(lane, baseline, v)`, the base an edit, a file read or a setup default writes. What plays (value, interpolation, override, latch) lives only
in players: an edit's value reaches them by `postPlayed` or a lane change's TEMPORARY post, a new or moved lane by the
publish at the next block. A set no player plays has no playing state and shows its model.

## Param value layers (P5 layers a1)

A param's value is three layers, as #5425 has them: `clamp(baseline + clip offset + node offset)`.

- The **baseline** is the owner's: a synth's, a kit's, a sound drum's, an audio or MIDI track's
  (`project::Song::baselines`, `project/baselines.h`): `DocBaselines` per owner, its params by id, its cable routes by
  the cable's depth id (amount and polarity together) and its CCs by number. An owner, param, route or CC with none
  reads 0. The song's own params, expression and the arp have no baseline (0). `baseline_owner_of` says whose baselines a
  lane's owner reads: a clip of an audio, MIDI or CV track reads its track's (by `topology.track_of`), a kit row its
  drum's.
- The **clip offset** is the lane's (`DocAutoParam::clip_offset`): its clip value less the baseline, in every set of
  the owner, the clipless set (`BackedParams{owner, nullopt}`) included. A set with no owner (a store being read, a
  copy, a preview) holds its values over baseline 0 (`kUnownedBaseline`).
- The **node offsets** are each node's, from the clip value (tempo's nodes are absolute: `absolute_nodes`).
- The **nodes are a version** (`LaneVersion`, `project/param_automation.h`): an immutable payload holding the nodes and
  their node-state id, shared by the lane, the undo records that hold it and any copy of the lane. `write_nodes()`
  copies it first when anything else holds it, then gives it a fresh id; `restore()` gives an undo record's version
  back; `clear_nodes()` empties a lane without copying. Every lane starts at one constant empty version
  (`kNoLaneNodes`). A lane swaps versions inside an edit guard, and a payload nothing holds any more goes to the host's
  retire hook (`deluge_model_retire`). On the interaction tier the app holds it by its own link
  (`util/model_retire_queue.h`, no allocation whatever the burst) until the render has begun two blocks since, so a
  render reading a published payload never sees it freed; other tiers free it at once. A
  recording's commit gives the working copy a version of its own, so the render never copies one. Publication knows an
  unchanged lane by its id (`PublishedLane::equals`).

A song saved before layers takes its baselines once, as read (`project::take_baselines`, run by `bridge::loadSong`
after the read): each owner's from its clipless set where it has one, else its first clip's (its lowest clip id), and
every lane of the owner's sets becomes an offset from them. Values do not change. A song saved with layers reads them as
saved (below).

An engine collection knows the frame its lanes are in (`ParamCollection::setBaselineOwner`): the song's baselines and
its owner, named at load (`bridge::frame_all_by_owner`) and at every bind. A copy takes its source's, so a clone or a
parked manager needs no conversion; a bind into another owner's slot moves each offset by its old baseline less its new
(`rebaseTo`). `baselineOf(key)` and `frameOf(key)` give a lane's baseline to the kernels; `bridge::frame_of(LaneTarget)`
does for a target, `project::baseline_for(song, address)` for an address.

The render reads a baseline only where it is published: each `LaneSnapshot::Base` holds a lane's clip offset and the
baseline it is an offset from, published together, so the render never pairs a new baseline with an old offset. A
baseline change (`model::set_baseline`) republishes the owner's collections' headers and shares every `PublishedLane`
(`publishedLaneCopies()` counts the copies). A recorded write or an Edit's command carries its lane's baseline in its
`RecordEvent`, read on the interaction tier.

A lane is held while it changes its param: a clip offset or nodes (`project::held`). An unheld lane reads as its
owner's baseline and is no entry, so a save omits it. The stores stay dense for now: today's engine collections bind
the model's vectors (a cable set its depth lanes, a MIDI clip's collection its CC list), so dropping a lane from them
waits until P5 retires those collections. A MIDI clip's CC list is structure, not a layer: it says which CCs a launch
sends, and sparseness never removes a listed CC.

### The saved layers

A song saves its layers (`bridge::saveSong` sets `Serializer::writesLayers`), in our JSON, with the root attribute
`"paramLayers": 2`. Each lane is a map, written by `bridge::writeLaneMember` and encoded by
`project::encode_layered_lane`:

```json
"lpfFrequency": {"clipOffset": 100, "nodes": [[96, 1, -536870912], [192, 0, 0]]}
```

`clipOffset` is the lane's offset from its owner's baseline (an int64: a clip value may overshoot int32 and must survive
a save), and each node is `[position, interpolated (0 or 1), offset from the clip value]`. An unheld lane is left out,
a missing `clipOffset` is 0, and `nodes` is written only for a lane with nodes. Two things stay whether held or not,
because they are structure: a cable's `amount` (a reader keeps a cable only with one) and a MIDI clip's CC entry (its
`value` only while held). A save writes what the store holds: the override a live control holds for an automated
param is not saved, as #5425 saves the clip value.

Each track saves its baselines under #5425's names (`model/project_bridge/baseline_codec.h`), a baseline of 0 left
out:

- a synth or sound drum: `presetPatchedParams` and `presetUnpatchedParams` by param file name (the `kParams` table's,
  which is `paramNameForFile`'s), `presetPatchCables` and `presetPatchCablePolarities` by route key
  (`destination.source[.source]`, the sources from the destination outward, as #5425's `patchRouteKey`), a polarity
  written only when unipolar;
- a kit or audio track: `presetUnpatchedParams`;
- a MIDI track: `presetMidiValues`, keyed `p<cc>`.

A load sees the root attribute and hands the reader a `bridge::LayeredRead`: each element's baseline tags go into it by
the element's holder, each param element's store is cleared before it is read (`bridge::clearLanesForLayeredRead`: a
lane the file leaves out holds no offset), each lane is read as saved, and once the outputs and drums have ids
`bridge::installBaselines` gives each its baselines in place of `take_baselines`. A value beyond 2^52
(`project::loadable`) is refused: its lane is left cleared, reading as its baseline. A file with no `paramLayers` reads
as before, values over baseline 0.

A clip plays every nonzero route its owner holds, whether or not its set holds a cable for it: the cable set patches its
own cables, then the owner's routes it lacks (derived cables, `PatchCableSet::listWithDerived`), while it has slots. A
derived cable's lane is the set's own, offset 0; the model and a song's save hold only the clip's own cables, and an
edit of a derived route's strength makes it the clip's (`bridge::cable_lane_at`). A preset writes every cable the clip
plays. Before `"paramLayers": 2` (and in #5425's files and songs saved before layers) a clip played without a route it
lacked, so a load of those pins each such route at clip value 0, a cable at offset minus the route's baseline
(`project::pin_lacking_routes`), and the song sounds as saved. A MIDI clip sends only the CCs it holds.

The decoded document (`project::decode_song`) holds the same layers as the engine's load: each owner's baselines, and
each set's lanes as offsets from them. The load's layer steps (taking each owner's baselines, pinning the routes a clip
lacks) are written once over any param holder (`project/param_holder.h`), so the engine's song and the document run
the same code. The document writes a layered save the way the firmware does: `project::encode_set` (`project/param_encode.h`)
walks a set's layout (`plugin::SetMember`) for both, and the equality check compares a layered save's param members
with what the document writes back.

The clean format (`src/project/schema/param_schema.h`, schema revision 13) carries the same state on the records that
own it: the song's `params` (its master chain's set, at its values: a clean load takes the song's baselines
again, as from any file), each output's and sound drum's `baselines` and
`ownParams` (its clipless set), each clip's `params` (an audio or MIDI clip's own set, a synth or kit clip's over its
track) and each kit row's `params` (its drum's set in the clip, on the drum's first row). A set names its lanes by
their params' file names and its cables and their depths by route key; a lane is the layered JSON's map, an unheld one
left out, except that every cable depth and CC a set has is written (which ones it has is its structure). A baseline
table is a closed record of `params`, `routes` and `ccs`: a param or CC at zero is left out, a held route is written
even at amount 0 (an empty entry), and a route's polarity only when unipolar. A clean load refuses a number that is
not whole at its path; it drops, noting each, a lane holding a value beyond 2^52 and a MIDI lane naming no real CC
(0–119, or the unassigned lane); and it keeps a lane name its plugin does not know in the set's extras, to write it
back.

## Recording while playing

While a clip records, the render owns a working copy of each lane it records into
(`modulation/automation/working_copies.h`) and is its only writer; the model's lanes are written by the interaction
tier alone. A knob, MIDI or MPE write takes the undo snapshot on the interaction tier, makes the lane's working copy if
it has none (the lane copied, with room for what the write can add and for every write still queued), and posts a
`RecordEvent` (`modulation/automation/record_events.h`) with what the live-record kernel reads beyond the lane's nodes:
the play position, the clip's length, direction and cut position, how far ahead to clear, the tick length. The render
writes the queued events into the working copies at the start of its next block, before it ticks; what the kernel
decides from the nodes (whether the region's start interpolates, which node of a straight run to drop) it decides then,
so a second write before that block sees the first. A lane being recorded plays its working copy.

The commit (`commitRecording`) runs before the interaction tier itself reads or edits lanes (each recorded write,
every Edit, undo and redo, an automation delete, a recorded note's MPE values), and before every job
(`commitBeforeJob`): with the render excluded it writes what is still queued, then copies every working copy the render
changed into the model and marks it for publishing, so the interaction tier sees every value recorded and nothing lands
after its edit. When recording stops the copies are released (retired: the render may be in a block that reads one);
undo and redo end the take too, since they rewrite lanes a copy would overwrite at the next commit. An event made in
another song, or whose lane has no copy any more, is dropped; a song being freed hands its queue over or drops it, and
its collections' copies go with them. With the queue full, or a lane with no address, the interaction tier writes the
copy itself, with the render excluded, after what is queued. The kernel writes the base after reading the old one,
where the cleared stretch returns to; the interaction tier sets only the played value.

A copy is held for the take (a knob's lane, which the latch may write), or while written: an MPE lane's copy is
released by a commit that finds the render did not write it since the last, so a take across many notes does not fill
the table of 32. Out of memory to release copies, they are ended instead: neither tier plays or writes them, and a
later commit frees them.

The latch's drift-back writes the working copy and logs no undo: whoever made the copy took the take's snapshot. A
lane a knob overrides while recording gets its copy when the knob turns (the latch may drift back on it, armed clip or
not); when recording starts, and before the job after a take ended, the lanes a knob is overriding get theirs, which lanes
are overriding read from the players with the render held off one param manager at a time. Only the commit before a job makes these copies: an
edit that ends a take and commits along the way gets none before it is whole. A latch on a lane without a copy plays on
and writes nothing.

An Edit on a lane being recorded (a value or region from the automation view, a paste, a delete, a cable's base)
changes the model at once and posts the same change to the render as a `LaneCommand`
(`modulation/automation/lane_command.h`), held by the interaction tier until the commit after the render has made it to
the working copy, in order with the values recorded; the next commit carries both. A delete posts its command from
`AutoParam::deleteAutomation`, so a shift-turn's delete while recording carries it too, and a base set outside an Edit
(a knob on an unarmed clip, a value set with no recording) posts one. Any other change to a recording lane ends the
take for its collection instead (`endTake`): an edit of every lane at once (shifting, trimming, repeating, deleting or
inserting time, nudging, reversing, stripping), and the engine's own setters that rewrite a lane (a region written
outside an Edit, a note's MPE values written or cleared, MPE moved with a note, a CC's automation moved to another CC).
What is queued is written and the copies committed and released first; the next commit before a job makes copies
again for lanes a knob still overrides.

### Arrangement takes

While the arrangement records a clip, the clip a knob turns is cloned into a take (on the interaction tier), and the
take repeats its source at every loop end; a row with its own length repeats at its own end
(`modulation/params/staged_repeat.h`). The render never writes a model lane or makes a clip or a collection for it:

- At the loop end the render appends the repeat's notes and the length, swaps in the repeat's lanes staged ahead, and
  counts the repeat (`TakeRepeats`, on the take clip and on each such row). Each collection the repeat appends to holds a
  staged snapshot (`ParamCollection` `staged_`), its lanes with the next repeat appended, built from copies at the end
  of each job (`restageArrangementTakes`) and again when the source's collection republishes. The render swaps in all
  of a take's staged snapshots or none (a miss, `stagedRepeatMisses`: the repeat plays its old lanes until the next job
  publishes it); the snapshot it replaces is superseded, for the interaction tier to retire. A publish of a collection
  first drops its staged snapshot and retires its superseded one, which share its lanes.
- A working copy of the take's lanes stays live across the loop end: the render appends the repeat into it from the
  source's published lanes, within room the restage reserved, and records on through the seam. Each copy records how
  many of its take's repeats it holds. A copy the render cannot append into (behind its take, without room, its source
  lane not published) has its take ended instead (counted, `copiesEndedAtLoopEnd`); the next commit carries it.
- The interaction tier appends each counted repeat into the model first thing in every commit
  (`catchUpArrangementTakes`, with the render held off until the copies are committed): into a lane's working copy if it
  has one not holding the repeat yet, else into the model's lane. A copy is made from a caught-up take, so it holds every
  repeat counted.
- An audio take's loop end takes a spare instead of cloning: a clone of the source made in the restage pass, its lanes
  published, with room reserved in the containers the loop end inserts it into (`AudioClip::spare`; a miss is counted,
  `audioSpareMisses`, and the take does not go on). A spare is in no container, so no save or undo sees it, and is
  remade when the source's lanes republish (not when its sample or settings change); it is deleted with its take or when
  recording ends. Its clip id is taken when it is made, so the last, unused one of a recording keeps its id: clips made
  after the recording have ids one higher than if the render had made the take.

None of the render's own edits ends a take now; `endTake` on the render (counted, `renderTakeEnds`) only ends the copies,
and the next commit carries them.

Alpha counters: `renderUndoCalls` (undo logged on the render tier), `renderNodeGrowths` (a recorded write the reserved
room did not cover), `recordRingFullFallbacks`, `recordWritesWithoutAddress` (written by the interaction tier),
`workingCopyOverflows` (a lane not recorded into: the table of 32 was full or out of memory) and
`latchWritesWithoutCopy`, and for arrangement takes `stagedRepeatMisses`, `stagedRepeatSwaps`, `copiesEndedAtLoopEnd`,
`renderTakeEnds`, `audioSpareMisses` and `renderMadeCollections` (a collection made on the render). param-record-diff
checks across its recorded cases, the latch included, that the render logs no undo, reads and writes no model lane,
allocates nothing and grows no lane; that 70
writes with no render block between them leave the lane, its base and its played value as the same writes a block
apart; that a write undone before the next block stays undone; that a lane overridden before recording starts, or
when its take is undone, is copied, latched and given back by undo; and that a region, a delete, a paste, a shift, a
length change, a region written outside an Edit with a value still queued and a knob's base on an unarmed clip all keep
what was recorded around them, and that a take the render ends writes no model lane and is committed by the next commit. edit-undo-redo checks the table: found,
committed only once written, held for the take or while written, dropped, released and refused past its size, and a
snapshot built apart from being published. arrangement-take records the generated song RS_ARRANGE_TAKE (a synth, a kit
with a half-bar row and an audio clip) into the arrangement with knobs turned, a late one across a loop end, and its
source edited mid-take: the takes' lanes and output against its baseline, what the render plays across each repeat
checked on the render at each loop end, every repeat staged and swapped, every audio take a spare, nothing left after
recording, every collection's published lanes its model's, and no model read, write or collection made on the render.

## How the render reaches a lane

The render plays lanes it cannot change: each collection's published snapshot
(`modulation/params/lane_snapshot.h`), an immutable copy of its lanes with nodes, one SDRAM allocation per lane and
one per snapshot, keyed by paramId (which no re-patch or MIDI learn changes). The snapshot also holds every lane's
base, nodes or not (`LaneSnapshot::bases()`, by the same key: a set's params by param id, cables by the paramId of
their source and destination, CCs by CC number), and a sound's cable snapshot holds the cable records in their routing
order and the compiled routing (`CompiledRouting`, `modulation/patch/compiled_routing.h`). The routing is immutable and
shared: `PatchCableSet::setupPatching()` compiles a new one with the render held off and lets go of the old, a cable
set's copy (the render's arrangement-take clones among them) holds the same one, and each snapshot holds the one it
was built with; the count is atomic, as holders come and go on both tiers, and the last holder frees it. A sound-family
instance's render reads them through its player ("The players" below); the rest of the render plays the engine's
played values and the set's routing. Every lane read on the render -- the
lane's next node, the value at a position, whether a param is automated -- goes through `ParamCollection::playedLane()`
(or `ModelStackWithAutoParam::laneView()`), a read-only `project::LaneView`. A lane with no nodes is an empty view,
base 0; every reader stops there. On the render a lane is the published snapshot's, framed by the published baselines;
a lane being recorded plays its working copy instead ("Recording while playing" above), in the same published frame,
so a Track Link turn of its baseline moves it at the turn's publish. The interaction tier reads the model, a playhead
move's section included: the render is held off for it, and the model is what the operation's end publishes.

The render reads no lane, base or baseline from the model. A collection keeps two snapshots apart: the one the render
plays (`played()`, render-read) and the newest the interaction tier built (`newest()`); the interaction tier reads
the newest. A collection's lanes and bases are installed before the render first reaches it (a `DirectInstall`, built
off any hold): a bind on the interaction tier builds the snapshot of each collection no player binds yet, then installs
it inside the bind's own hold. One whose played snapshot is its lanes keeps it; one whose lanes moved where no walk
reached them (held back in a batch, or hibernating) takes them. A collection a player binds already keeps riding the
batch. A bind inside an operation builds only whole sets, ones the operation has not written since their lanes were
last built (E499). A collection the render meets with no snapshot plays nothing, base 0, and the read is counted
(`renderUnpublishedReads`); so is a render read of the live baselines (`ParamCollection::baselineOf`).

A runtime collection bound to the model finds its lanes there by id: it holds a `bridge::ParamStoreHandle` (the song,
and the tree key of its slot or the song's master store, `model/project_bridge/param_store_handle.h`), not a pointer
into the slot, and resolves it at each use: a `ParamSet`'s store, a MIDI collection's CC list, a cable set's depths
and cables. On the interaction tier a handle keeps the slot its last lookup found while the stamp of the map it searched
holds (`project::StampedMap`: every insert, erase, extract, clear, subscript or assignment renews it); the render
looks it up each time. A slot erased and made again is the one it reads; a slot the model no longer holds reads as
unbound, and a write then gives the set a store of its own. A collection frames its lanes by its song's baselines, read
at each use.

The interaction tier publishes (`modulation/params/lane_publication.h`). Every path that hands out a collection's lane
to write, or rebinds its store, marks the collection. The outermost `LaneOperation` -- an Edit applied, an undo or redo
-- publishes when it ends, and each app-loop job's end publishes and settles the marks: between the steps of an
operation a collection's storage may be mid-change, and a caller may hold a lane across several writes. Publishing walks
every param manager the render can play (the song's, each clip's, each note row's, each track's and sound drum's
clipless set; not the sample preview's, which is not song state), so a collection parked in undo history, or a
hibernating instrument's, is never read; for each marked collection whose lanes, bases, cable records or routing differ
from its newest snapshot it builds a new one, sharing the lanes that did not change, and holds it for the job's song
batch (`modulation::LaneBatch`, `RowBatch::lanes`): it is handed over with the rows the same operations changed, and the
render installs it at the batch's take, at a block's top, bringing the collection's next event forward. Publishing holds
the render off no more. A collection built twice before a hand-over keeps one entry, the newer. A next repeat of an
arrangement take rides the batch too, stamped with the repeat it was built for: a loop end before its take plays on (a
miss, counted). A song not yet current is installed whole before it is handed to the render (the load's arm, a cleared
song's swap, the boot song), as are a spare before its hand-over and the sample preview at its bind: no batch carries
them, and the render reaches none of it first (`DirectInstall`; `directInstallsInReach()` counts a breach, which fails a
golden run). A snapshot the take displaces is retired at the next publish point, as the batch the take displaced is, so
a settled song keeps none it replaced; one a direct install replaces is retired too
(`AudioEngine::retireMemoryReserved`). A batch that goes untaken (withdrawn for a song no longer current, or freed with
it) frees its snapshots, and a collection whose newest one it held plays on what the render plays, marked for the next
walk; what is held for a song no longer current goes the same way at the next song's publish. A snapshot shares each
unchanged lane, counted: a lane goes with the last snapshot holding it, in any order. A destroyed collection's snapshots
are freed at once, being out of the render's reach with it, and its entries leave the held part and any waiting batch.
Out of memory, the newest snapshot stays and the collection stays marked. A publish reads its collection once: one walk
of its stored lanes (`gatherRows`), with the store resolved once for the walk and the owner's baseline table once
(`ParamCollection::BaselineReader`), gives a row per lane -- key, lane, clip offset, baseline -- sorted by key (a cable
set walks in cable order); the comparison with the published snapshot and the new snapshot are both made from those
rows. Before, a publish walked the lanes up to six times and resolved the store and two baseline maps on every probe. On
the device, a Glitchy_2 arm publishes 148 collections in 26 ms (72 ms before), and its settle step takes 40 ms (84 ms
before). The stream bench's `STREAM-BENCH-ARMED` line reports the arm publish's time and collection count
(`arm_publish_us`, `arm_publishes`); the settle step is `STREAM-BENCH-LOADPHASE`'s `step_ms`. Out of memory for a
collection's rows, its publish fails as above.

The render writes no model lane. A node
at or past a published lane's length is played without it, and a value set on
the render (a stopped synth clip's mono expression cleared) is played at once; each is posted to the interaction tier
(`requestStrayNodeErased`, `requestLaneBase`), which does it before its next job, if the song still plays that
collection (its address and serial) and the lane is as the render saw it: still ending in that node, or still holding
the base the render replaced. A base the render does not change is not posted. On a working copy the render erases the stray node or sets the base
itself, since it owns the copy.

Only the interaction tier changes a collection's lane storage: a cable's or a CC's lane added or erased, a store
created, bound to the tree's or copied out of it. Each change runs inside `EditGuard{ModelEdit::ParamStore}`, and a
lane's node edits inside `LaneNodes`, `NodesAtIndex` or `NodeKernel`. None of these holds the render off
(`deluge::bridge::holdsRender()`): the render reads lanes and stores only through what is published to it, so an edit
in progress is never seen, and a store a change replaces is freed at once. A read on the render that reaches one
anyway is a fault (`renderModelReads`): it finds nothing and changes nothing, getting the unheld lane
(`deluge::modulation::renderFaultLane()`). A recording's commit holds the render off for its hand-over
(`commitWorkingCopies()`), since the render writes the working copies the commit reads. Note vectors and rows (`Nodes`)
and the records (`Records`: the owners' record stores, the baselines tables, the topology's track list) still hold it
off: the render walks them in the model. The song's settings record (`Settings`, probe container `SETTINGS_RECORD`)
does not: the render reads it only as the pass's batch published it. A clip's fields and an audio clip's record
(`ClipRecord`, probe container `CLIP_RECORD`) still do: the render reads them only as the clip's view
(`model/clip/clip_view.h`), which the batch carries, but writes them on its tick (a take's length and section, a launch
style, an overdub's basics, an audio clip it makes) until P5-5 W4 moves those writes off it.

The render tier is what `deluge::memory::onRenderTier()` says: the audio tier, or a render block
(`deluge::memory::RenderBlock`) for the tier that entered it: `deluge_app_render`'s, a host harness's, and each block of
the offline export loop (its recorded values, ticks and render, as `deluge_app_render`'s block holds them). A storage
task that preempts an export block is not the render.

Alpha counters: `renderUnpublishedReads` (a lane, base or baseline the render read with nothing published),
`renderModelReads` (a lane or param store the render reached in the model: a fault, which finds nothing; an alpha device
image freezes with E485, and the golden harness fails a run with `RENDER-MODEL-READ`), `renderModelWrites` (a lane it
wrote in the model), `staleLanes` and `publishFailures` (a snapshot that differed from its model after
a publish, or could not be built), `laneRequestOverflows` (a request the full queue dropped), `publishedBytes` (the bytes
published lanes hold, reported as `LANES-MEM` at each stop), `unheldLaneWrites` (a write found in the unheld lane at the
render's next miss, undone) and `laneSplits` (a lane the interaction tier resolved that is not the one the render's
lookup finds: playback would miss an edit to it). render-song (`RS-SNAPSHOT`), the goldens (`RP-SNAPSHOT`) and
param-record-diff fail on a model read or write, or a dropped request; edit-undo-redo checks every collection's snapshot
against its model after each edit, undo and redo (`EUR-SNAPSHOT`); playhead-moves checks the out-of-memory path
(`publish_oom`) and the two requests (`PM-SELFREPAIR`, `PM-CLIPSTOP`). The goldens (`RP-LANES`), render-song (`RS-LANES`), param-record-diff and edit-undo-redo fail on
either; edit-undo-redo also drives a render-tier miss on an unbound set and checks the write detection. The
structural-edit probe's `PARAM_STORE` render count gates the render's store changes (`RP-STORE`, `RS-STORE`,
param-record-diff per block, edit-undo-redo). edit-undo-redo checks over the corpus, before and after its targets'
mutations, that every unpatched and patched lane the render's lookup finds is the one the owner's address resolves to.

## The players (P5-4a2b1b, P5-4a2b2a, P5-4a2b2b1, P5-4a2b2b2, P5-4a2c1, P5-4a2c2a, P5-4a2c3a)

The render plays each sound-family instance from its player (`processing/players/`): a `SoundPlayer` for each sound
(a synth, each sound drum: its unpatched, patched, cable and arp sets) and a `TrackPlayer` for each output's own
chain (a kit's FX and arp, an audio track's), and the song holds a `TrackPlayer` for its own params, the master's
chain (`Song::track_player()`; `Song::reads()` gives it on the render). A player holds a `lane_play::PlayState` per param, in fixed arrays sized
by the engine's counts, stepped over the lanes of the sets it is bound to through `PublishedSource` handles: lanes as
`playedLane()` gives them (the working copy while recording, else the published snapshot's),
bases from the published bases, a cable set's records and routing from its snapshot (the routing held while bound).
Each instrument (a synth, a MIDI or CV track, a kit) also holds an `ActiveClipSets` for its active clip: a block per set
it plays outside the sound family, each on its own schedule since a row may play from its own position. A block's
kind is data, the sink it reports to and how its slots are keyed: `kMonoExpression` (a clip's own expression),
`kRowExpression` (each melodic row's and each kit row's, the receiver the row's drum), `kClipCCs` (a MIDI clip's CC
lanes, keyed by CC number with room for every CC, sending each change through `MIDIInstrument::ccValueChanged` and
taking the manager's schedule at its bind), `kClipArp` (a MIDI or CV clip's own arp set, which
`NonAudioInstrument::renderOutput` reads) and `kRowArp` (a MIDI or gate drum row's arp set, which the kit's per-row arp
reads). Every player steps on one `LaneEngine` (its countdowns, the step
of each due lane, the tick interpolation, the drift-back): an owner differs only in its sets, how it indexes their
slots and what it does with their changes. Each collection records the player bound to it (`ParamCollection::binding()`,
and `playedByPlayers()` once one ever was); a collection that goes unbinds it first. No manager steps or ticks a set on the
render: `AutoParam` has no render step or tick (P5-4a2b2b2), and every set the render plays is bound to a player.

- **What reads it.** Every render reader takes `players::ParamReads` (`unpatched(p)`, `patched(p)`, `depth(c)`, the arp
  values, the routing's program and destinations, ...). `Sound::reads()` and `Output::track_reads()` give the player on
  the render tier when it plays the sets the render would read. Elsewhere they give `ManagerReads`, whose structure
  (routing, cable order, automation) is the model's as it stands (a cable just made routes before its publish) and
  whose values are the player's where one plays the sets (`players::shownValue`). A render read that finds no player
  playing it is counted by site (`players::ManagerReadSite`: a sound's, a track's, the song's, the song tick's
  automation check and step, an arp's, the sample preview's; `RS-PLAYER-READS`), and render-song fails on any.
- **The switch routine.** `Output::bindPlayer()` (a synth, a kit's `bindTrack`/`bindDrum`, an audio track) binds the
  players to the sets the output now plays (its active clip's, a row's, else its clipless set), derives every value
  where the clip stands (an automated lane `seek`s, any other takes its base; overrides cleared), then does the switch
  work from the player (`performInitialPatching`, the reverb). `setActiveClip` and `setupWithoutActiveClip` call it;
  a clip or row whose player no switch has bound binds it when it next steps. Players bind on events, not by polling:
  a row inserted, deleted or swapped (`NoteRowVector`'s primitives), an expression set created and a publish each
  announce themselves (`ParamCollection::noteSetChanged`), and only a block that follows an announcement walks the
  players (`players::playBlock`: late binds, counted as `playerLateBinds`; follows; the clip players refreshed, each
  row keeping where it stands). Host builds re-check the old walk every block and count a player left
  on sets nobody announced (`RS-PLAYER-BINDINGS`). A player plays a set, not a manager: a row added, deleted or moved
  moves its manager but not its sets, so the player plays on, keeping its cursors; it holds no manager pointer. A clip player's room for rows
  is made off the render (`players::reserveExpressionRoom`, the most rows of any of the instrument's clips), so a launch
  on the render binds into it with no allocation. The audio take loop keeps every played value across its rebind (`TrackPlayer::keep`), and a
  cable relayout (a cable added, removed or re-polarised) each surviving cable's cursor.
- **Stepping.** A clip's or row's `processCurrentPos` hands its players what its manager took (an `Advance`), found
  by owner (`Output::playersFor(clip)`, `Instrument::playersFor(clip, row)`: a `players::OwnerPlayers` of the instance's
  player and the clip player, each null where it plays another owner): each binding of the manager's sets steps (an instance's player once for all it plays, the clip player
  each of its sets: `Binding::advance_set`), keeping its own countdown, stepping each automated lane due and reporting
  its next event, and the clip comes back at the earliest. The song's set steps where the song's manager stepped (the
  arranger; in session only while recording to the arrangement: `players::stepSongParams`) and ticks at the song's
  tick. Every site that cuts a manager's or a collection's countdown short (an
  automation edit, a seek, a publish, a staged repeat) calls `scheduleNow()`, which tells the player
  (`Binding::schedule_now` / `schedule_all_now`); a ping-pong turns its interpolations (`Binding::pingponged`); a set
  read from the model recounts its automated lanes before each advance (a recording changes them with no publish). It
  follows the managers' seeks and grabs (a playhead move, `Binding::sought`/`grabbed`). While recording it writes the
  drift-back into the lane's working copy, with the checks around it: the stray trailing node, the latch with no copy,
  E483. It ticks at the block's tick sites (the clip player once per block for all its sets). A lane whose nodes change keeps its cursor and meets them at the next node, as a manager's does.
- **The reactions: one owner each.** A change to a value a player plays (a step, a tick, a seek or grab, a command, a
  follow) is reported to its owner (`ChangeSink`): a `SoundPlayer`'s Sound runs `playedValueChanged` (the view flag,
  then `Sound::reactToValueChange`: the param LPF and reverb flag of a patched param, a cable's patching, the arp rate),
  a `TrackPlayer`'s output the view flag, a clip player's block its kind's reaction (`ccReaction`, through the
  instrument while its output plays in the arrangement; `expressionReaction`, to `expressionReceiverOf`: the
  instrument's poly or mono event, or the row's drum). A set no player plays reacts through the same bodies
  (`players::reactUnplayed`, behind the gates the managers kept: the clip active on its output, the output active in
  the arrangement). What the interface shows or schedules comes from the lane's change in the model:
  `model::onLaneChanged`, to which every lane write's notify forwards, makes, in the order the managers' notifies made
  them per set kind (`ParamCollection::kind`), the automation summary, the written value posted to a player that plays
  the set, the view flag by the lane's owner and the next event (the set's player and the lane's timeline, while the
  clock runs and the timeline plays automation), the delay's reaction (deferred inside a playhead
  move), a source volume's silence crossing (`PatchedParamSet::noteSilenceCrossing`, the model's to see: a player
  cannot see automation appear), the cable summary and reverb flag, and `reactUnplayed`. No collection overrides the
  notify any more; no change reacts twice. A note-on takes its MPE values from what plays (`NoteRow::getMPEValues`
  through `shownValue`), and a note's release cancels its row's overrides on the player too.
- **What the snapshot does not carry** reaches the player as a `PlayerCommand` (`OVERRIDE`, `LATCH`, `TEMPORARY`,
  `CANCEL_OVERRIDES`): every interaction-tier write of a played value, applied at once with the render held off (the
  binding found from the collection), the command first following any publish the render has not followed yet, so the
  interaction tier's next read is what plays.
- **The value playing now** (`players::shownValue`, `playingValue`): every interaction reader of a played value — the
  shown facts, the knob's old value, the automation editor, an edit's old value and its consequence, the delay and
  stutter reactions, the old values `AutoParam`'s edits notify with — reads the player playing the lane, else the
  model (the song's included: its volume, tempo and reverb reads, the
  performance view's knob positions, the arranger's tempo at a position). A set no player plays shows its model
  (P5-4a2c2a): an unautomated lane its base, an automated one its lane where a player last played the set or an unbound
  seek or grab put it (`ParamCollection::notePositioned`), never positioned its base. A set no player plays has no
  transient state: a stutter, override or latch on it does nothing, an edit writes its base. A bind derives every slot
  from the model at the bind position (a MIDI clip's CC block included); the song's set, bound at a load or a swap,
  plays its automated lanes' bases outside automation mode.
- **A lane change carries its values** (`model::LaneChange`: before, after, whether the automation changed, whether
  the lane was and is automated, whether the value keeps interpolating): an edit names the value it wrote, a seek or
  grab the lane's value there (the lane-play kernel run on a scratch `PlayState`), undo the value it restored, a
  delete, paste or stolen node what plays on both sides. `model::onLaneChanged` makes its effects from those values
  alone; a post sends the written value, and a new override the time it was taken (`lane_play::override_stamp`). A
  region edit with the playhead outside the region posts nothing: the player keeps playing its automation.
- **The checks.** No manager steps or ticks a set on the render: those paths are gone (P5-4a2b2b2), so every set the
  render plays has a player; `RS-MIDI-OUT` and `RS-CV` pin what a MIDI or CV instrument sends, in order, and
  `RS-REACTIONS` the reactions by kind (LPF, patching, arp rate, reverb flag, expression event, CC sent) whichever path
  made them, recorded with every render-song record. A manager holds no cursor to read (P5-4a2c2b): tests read what
  plays (`players::shownValue`) or the model, and the compiler refuses anything else.

Still the managers': bend ranges, read from the expression set's model field; binding, ModelStacks and structure reads
(below).

## Players and addresses (P5-4a2c3a)

The render reaches params through players only: every render read of a value or an automation summary is a player's,
and render-song pins every `ManagerReadSite` at zero over the corpus. The song's own set is stepped by the song's
player (`players::songParamsAutomated`, `players::stepSongParams`), a clip's or row's sets by the players its owner
names (`playersFor`), every row by its clip player (each clip's rows are given room off the render before they can be
bound: `InstrumentClip::reserveRowRoom`; `RS-PLAYER-ROOM` fails on a row bound with no room), kit drums and clipless
sets by their sound's or track's player, and the sample preview by its drum's player (`AudioEngine::bindPreviewPlayer`).

The interaction tier reaches a lane by its address. `players::AddressIndex` is the one resolver from a
`project::ParamAddress` to the lane's collection: it holds each owner it has found under its `project::OwnerKey` (the
owner and the clip whose override it is) and finds a lane in a held owner without finding the owner again. It resolves
an owner as the write path does (`bridge::owner_lane_at`: as `lane_at`, and an instrument or drum with no clip its held
params) and lets go of every owner at once when what an owner resolves to may have moved: a set made or gone
(`ParamCollection::anySetChanges`), a clip, output or drum list changed (`model::topology_generation`), a row's pitch or
an output's active clip changed (`model::owner_generation`: a melodic row is keyed by its pitch, a MIDI or CV track's own
params are its active clip's), another song, or an owner adopting its id (`mark_stale`). An owner that resolves to none
is not held. It refuses the render, where every lookup answers none (host: `RS-ADDRESS-INDEX` counts any). The hooks by
address are `shownValue`, `playingValue`, `playingOverride` and `postPlayed`, and
`modulation::markLanesChanged(song, OwnerKey, space)`. Each has a `bridge::LaneTarget` overload for a lane its caller
resolved just now, which goes by the lane's collection; on the host, off the render, it checks that the lane's address
names the same collection through the index (`addressIndexSplits`). The collection overloads stay for code that holds
the collection: the collections themselves, `param_reads`, `AutoParam`, the sample preview (which has no address), and
the sites that run on the render (a note-on's MPE values, a launch's mono expression values, the song's automation mode,
which a song swap at a launch event switches).

Identity is by owner, not by manager pointer: the knobs' owner and the sound menu's (`View::knobOwner`,
`gui::ui::soundMenuOwner`, read lock-free by the render through an `OwnerKeyCell`), the automation notice
(`View::notifyParamAutomationOccurred(OwnerKey)`), a player's sources (`SoundSources::owner`, with the expression set
beside them), and a bend range's clip or row. A sound's reactions find the params its owner binds it to afresh
(`Sound::playedParams`). A player reads its manager's expression set beside its sets (the bend ranges), following one
made or gone after its bind at the next walk (`followExpression`), its sets and values kept. Host builds check every
block that each bound player's owner key names its owner as it is now (`RS-PLAYER-BINDINGS owners=`).

Still manager-bound until P5-4a2c3c (the interaction tier's lane work went off stacks in P5-4a2c3b1, below):

- binding: `playBlock`'s walk, the held-set lookups, the owners' bind routines, `soundSourcesOf`;
- ModelStacks: `processCurrentPos`, `reactToValueChange`'s stack, the UI handles (`SoundTarget`, the sound menu's
  stack params);
- structure reads and the interaction sites that hold only a collection or manager (the delay and stutter reactions,
  projection, the staged repeat, the working copies' marks).

## Lane work off stacks (P5-4a2c3b1)

The interaction tier reaches a lane by its address and works on it through a `bridge::LaneTarget`, never a ModelStack.
The resolver (`bridge::lane_at`, `lane_for_write`, `lane_exact`, `lane_exact_found`, `lane_following_take`,
`owner_lane_at`, `cable_lane_at`, `knobLaneAt`) walks from the owner to its set holder, then summary, collection and
`AutoParam`, and builds no stack (host: `resolverStackBuilds` and `targetStackBuilds` stay at zero over the corpus).
`bridge::doc_at` and `automated_at` read a lane's model lane by address; an instrument's input CC names its lane by
the owner's key (`MelodicInstrument::learnedLaneFor`, a MIDI output's override adding its CC lanes); the gold knobs'
owner is `knobLaneAt(song, focus)`, and a view points the knobs through `TimelineCounter::getActiveModOwner`.

A lane's operations are free functions over a `LaneTarget` (`modulation/automation/lane_ops.h`): setting a value or a
region, deleting, copying, pasting, trimming, swapping state, stealing nodes, reading the value at a position and the
distance to the next node, with a lane's loop length from its row or timeline (`loop_length_of`). The `AutoParam`
members are one-line forwarders to them until a2c3c. A lane's undo is its pair in the lane store (see "Undo records
the address" above); a cable edit's pairs name its sound (`edits::cableEditInStep`). The Edits (`SetParamValue`,
`SetPatchCable`, `PasteParamAutomation`, `DeleteLaneAutomation`, `SetCablePolarity`) work on the lane the resolver
gives.

A param's per-kind behaviour comes from the param tables keyed by `(params::Kind, id)`
(`modulation/params/param_behaviour.h`): `knob_pos_for` / `value_for_knob`, `indicates_middle`,
`records_unautomated_change`, `interpolates_with_float`, `may_interpolate`. The table does not cover four cases, which
are explicit: a patch cable's depth (the CableDepth mapping, a middle detent), an expression lane (Unipolar except the
mono pitch bend, never interpolating), a MIDI CC lane (Standard, interpolating), and the stutter rate's middle detent,
which follows its owner's stutter (`detent_follows_stutter`, asked through `model::stutterRateIndicatesMiddle`).

`LaneTarget::engine_manager` is read only where the engine's manager work is not off it yet (a set's unplayed reaction,
lane publication, the delay type, `param_set`); the
`lane-target-engine-manager` layer rule holds that list, and its count only falls.

What still builds a stack on the interaction tier, counted per file by `interaction-model-stacks` (1704 in 159 files,
from 1876 in 169), and what removes it:

- clip-wide edits (clear, shift, multiply, length, the session and track edits, the working copies' fan-out, MIDI
  learn's expression clear) and the render's binding in note rows and clips (`processCurrentPos`, `playBlock`'s walk,
  the bind routines): a2c3c;
- patching and sound setup (an instrument's note input and audition into its voices, the sound flags, the loaders, the
  slicer and folder import, the settings bridge): a2c3c;
- note-row stacks (note editing, note input from MIDI and MIDI follow's notes): the `note-row-stacks` ratchet;
- `Consequence::revert` and the undo records' address helpers: the new undo;
- the mod matrix's cable work: off stacks in a2c3b2 ("Model-first cables" below);
- the automation view's lane stacks (`getModelStackWithParamForClip`, the automation editor's layouts): a2c3c;
- the `AutoParam` member forwarders and the resolver's own counted builds (making a take or a cable, the stutter's
  owner, grabbing a region's values): a2c3c.

## Model-first cables (P5-4a2c3b2)

A sound's cables are the model's list, `DocParamManager::cables`, in edit order: an add appends, a removal takes the
cable out in place, a reroute or a polarity change edits the entry where it stands. A save writes that list
(`PatchCableSet::cableRecords`), a load fills it in file order, and a clone copies it whole, a cable its sound cannot use
now included, with its depth lane. A set binds the model's list (`PatchCableSet::bindCables`): the slot takes the set's
list, as `relocateDepthsInto` takes its depth lanes, on the first bind and on any rebind (a clipless set moving to a new
clip's slot), so cables and depths never disagree. A bind leaves the set's cables where its last compile put them. Every
edit resolves the list the set reads (`edits::cables::store_at` through `bridge::sound_cables_at`), never a slot found by
key apart from the set.

The player's set is a function of the list. Every compile (`setupPatching`) starts from the list's order, rebuilt into
the set first (`rebuildFromList`), never from the last compile's order; the compile then moves the cables the sound
cannot use to the end, as it always has. An unedited song therefore compiles as it loads, and plays as it did.

A cable edit is a model edit by the sound's address (`model/edits/cable_model.h`, `edits::cables`): `add`, `remove`,
`set_polarity`, `reroute`, `ensure` (create-on-edit) and `settle` (delete-at-zero) apply the mod matrix's host-free
decisions (`instruments/classic/mod_matrix.h`) to the list and its depth lanes, return what they did, and mark the
sound's cables changed (`modulation::markStructureChanged(…, StructureKind::Cables)`, the one structure-follow step
(P5-4a2c3b3)). The player follows at the next publish point: the publish rebuilds and compiles each marked set before it
publishes it, then recomputes the patching of the params the edits reached. `bridge::sound_cables_at` finds the set;
nothing in cable work reads `LaneTarget::engine_manager` or builds a stack. An index into the list is a place in edit
order (`edits::cables::index_in`, `index_of_depth`); `list_at` is the read of which cables a sound holds, and the menu's
patch cables page (`SoundFacts::cables`) and the automation view's cable-presence check (`automation_view::cableExists`)
read the list, so an edit shows before the publish.

Outside a compile the routing indexes the set's cables where they stand, so a rebuild there
(`rebuildFromList`) moves and removes none: it syncs polarities and appends the list's new cables; a reorder or a
removal waits for the compile its edit marked. Three paths take the list into the set that way, without the compile,
because their caller uses the cable's lane at once (and each also takes an add made earlier in the same job): a write that creates a cable's depth (`PatchCableSet::getAutoParamFromId` for edit, `edits::cableDepthLaneForEdit`,
and `bridge::cable_lane_at`'s polarity). Until a2c3c, the automation view's lane for an edit reaches the first through
its stack, a thin forward to `edits::cables::ensure`. An undo or redo follows at once (`modulation::followStructureNow`):
the consequences reverted after a cable's resolve their lanes through the set.

The automation scene's lane edits (the host's `AutomationEdits`) reach a missing cable through
`edits::cableDepthLaneForEdit`. A write (a pad's region, a two-pad line, the knobs' region, a paste) opens its own undo
step first, so the add's pairs join it (`edits::structure_step`) and one undo takes back the cable and the write; a selection
opens none, so the add is a parameter change. Where the mod matrix would refuse the add (the sound's cables full) or
the address names no sound, nothing is made and no step opens, so the redo history stays. `main` makes the cable with
no undo record at all.

The `interaction-cable-set-writes` layer rule counts, per file, a read of a set's compiled order (`->records()`) or a
write to its topology (`appendCable`, `appendDefaultCable`, `setPolarity`, `deletePatchCable`, `replaceRecords`) on
the interaction tier and in `sound.cpp`; its count only falls. Its exceptions are default patching (`sound.cpp`), the
load (`cable_bridge.cpp`) and the build (`param_build.cpp`). The reads of the compiled set that run only after a
publish stay: the automation view's cable scroll, the delay type's feedback check, the sample preview's own sound and
the projection.

## MIDI CCs and bend ranges model-first (P5-4a2c3b3)

**One structure-follow step.** A structural change the engine must follow (a sound's cables, a MIDI clip's CCs) is
marked per song (`modulation::markStructureChanged(song, owner, StructureKind)`, `Song::pendingStructure`) and
followed at the next publish point (`followPendingStructure`, from `walkDirty`), or at once after an undo or redo
(`followStructureNow`). Cables and CCs share it; there is no second mechanism.

**A MIDI clip's CCs are the model's list.** `DocParamManager::midi_params`, sorted by CC, is what a MIDI clip holds. A
CC lane is made, removed or re-keyed by a model edit by address (`model/edits/midi_cc_model.h`, `edits::midi_ccs`:
`ensure`, `rekey`), which edits the list in the structure step (`edits::in_structure_step`: each lane it makes, moves
or drops is a pair of the step's lane record, absent on the side where the clip lacks it) and marks the clip's CCs
changed; the
collection follows at the publish (`MIDIParamCollection::followList`). A look-up (`findDomMidi`,
`bridge::midi_ccs_at`) makes nothing. A display's make (`Record::No`) takes no undo step, so drawing a lane never
dirties the history. A knob's CC move (`MoveModKnobCC`) is one undo step over every clip of the track: undo
gives back the lane the move displaced, and the knob's CC by the output record's versions (refused where the knob's CC
has changed since); a refused move (no free CC) opens no step.
A pre-V2.0 clip's CC lanes are fixed up on the model at the song's bind (`project::fix_pre_v2_cc_lanes`, with the
loop length the clip read recorded), not on the engine.

**Bend ranges are model settings.** The records are what a save writes and what the UI reads: a clip's main and MPE
ranges (clip values "bendRange", "bendRangeMPE"), a kit row's finger range (the note row's "bendRange"; a drum bends by
its finger range alone), and, new, a clipless track's two (track settings "bendRange", "bendRangeMPE"). A gesture or an
incoming bend-range message sets one through `edits::bendRangeFor(output, clip, row, which, semitones)`, which goes
through the setting's Edit (settings take no undo step); the setting projection writes the expression set's copy
(`ExpressionParamSet::setBendRange`), which the players read. The copy is private to the set; only the projection, the
load and a new set's making write it (a new clip's or kit row's range from its MIDI input goes through the setting
Edits). The players' read moves to published sets in a2c3c1.

Only a synth track holds a set with no clip: a clipless MIDI or CV track holds no collections, so a bend-range message
or a learn on one finds no set and does nothing, as before (a kit bends by its rows and records no track range). A
synth's new clip takes or clones its clipless set, ranges and all. When its last clip goes, the clip's set returns to
the clipless slot and the track's records take its ranges (`bridge::hold_params`), where the track recorded one or
the set's differs from the device default, so a save writes what plays and an untouched track writes nothing. An unset
range reads as what plays (the UI's model reader asks the played set, else the device default).

**Format note.** A melodic track's element gains `bendRange` and `bendRangeMPE` attributes, written only when a user set
that track's range while it had no clip; every existing song and preset round-trips byte-identically. Firmware that
does not know them ignores them (the instrument readers skip an unknown attribute), so such a file loads on `main`
with the range at its default, as before.

The `interaction-cc-set-writes` layer rule counts, per file on the interaction tier, an engine CC make or delete
(`params.getOrCreateParamFromCC`, `params.deleteAtKey`), the old engine fix-up (`makeInterpolatedCCsGoodAgain`) and a
write to a set's bend range (`setBendRange`); its count only falls. Its entries are the loads' reads, the build from
the model and the projection.

## The descriptor

Each row is a `plugin::ParamInfo` (`src/plugin/types/param.h`):

| Field | Meaning |
|---|---|
| `file_name` | the name files give the param where they name it (a cable's destination, a learned knob); `paramNameForFile` reads it |
| `scope` | per voice or per sound |
| `default_value` | the word a new instance starts with; each owner's `initParams` writes it |
| `range` | the words the param can take |
| `mapping` | its `MappingKind`: how its word becomes host positions |
| `flags` | `ParamFlags`: CENTRED, MIDDLE_DETENT, NO_UNDO, FLOAT_INTERPOLATION, SMOOTHED, SMOOTHED_USER_ONLY |

The runtime's predicates (`isParamBipolar`, `doesParamIdAllowAutomation`, `paramNeedsLPF`, and
`modulation/params/param_behaviour.h`'s `indicates_middle`, `records_unautomated_change`, `interpolates_with_float`)
read the flags. One meaning
depends on state and stays a hook: the stutter rate's middle detent (`stutterRateIndicatesMiddle`), which a quantized
stutter doesn't show.

`tests/integration/scenarios/drivers/param_table_check.cpp` pins every row against the runtime: names, defaults, flags
and mappings, each against an oracle recorded from the code the tables replaced.

## Host positions

A host converts only through the mapping kinds (`src/plugin/types/param_mapping.h`) and never switches on a param:

| Kind | Knob (−64..+64) | Menu | Params |
|---|---|---|---|
| STANDARD | the word's top 7 bits, +64 for the top half step | 0..50 over every word | most |
| UNIPOLAR | the word's top 8 bits, offset | 0..50 over the non-negative words | phase widths, compressor threshold |
| PAN | STANDARD's | −25..25 | pan |
| CABLE_DEPTH | steps of 2^23, +64 at 2^30 | −5000..5000 hundredths | cable depths |

`preset_word` turns a preset's 0..50 number into a STANDARD word without the menu's end snap (50 is 2147483602), and
`knob_display_number` is the number a popup shows for a knob. Settings that aren't params (an arpeggiator setting, the
reverb's pan) call the same functions with the kind they share. Words are the plugin's: q31 here, possibly float in a
later instrument; CLAP's double values come at the L3 boundary through the same conversions.

## Effects

Every effect param is declared once, in `effects/params.h`, as an `EffectParam` (`effects/param_fragment.h`): its
name, the curve its word goes through around a neutral value (or none, for a word used as stored), the mapping and the
flags. The effect classes hold copies (`Filter::kParams`, `Delay::kRate`, …). An effect with curved params computes
them with a pure `params_from(words)` (`Filter`, `ModFx`) or `final_value(param, word)` (`Delay::kRate`,
`Delay::kFeedback`, `Stutter::kRate`, `Reverb::kSend`). The curves are the DSP library's
(`dsp/fixed/curves/param_curve.cppm`); the kernels themselves take final values and stay param-free.

An owner's table gives each effect param its id, default and scope: `effects::row(id, param, {default, scope,
extra_flags})` (`effects/param_row.h`) makes the row, taking the name, mapping and flags from the effect. The host
chain's table (`host/chains/params.h`, ids 90–116) and the Deluge instrument's effect rows (its shared
unpatched prefix and its patched filter, mod FX, delay and reverb rows) are built this way; the channel's rows (pan,
volume, pitch adjust, tempo) are the tables' own. Where a reader gathers several params of one
effect, the table names their ids in the effect's order (`host::chains::kFilterIds`, `kModFxIds`, `kEqIds`,
`kBitcrushIds`; `instruments::classic::params::kEqIds`, `kBitcrushIds`), and `effects::built_from` checks each list
against the effect's params at compile time.

The app's adapters (`model/fx/chain_inputs.cpp`, `processing/sound/fx_section_inputs.cpp`) read by those ids through
`model/fx/effect_reads.h` and know nothing of the curves. A chain's init (`model/fx/chain_params.cpp`) sets every row
of its owner's table: the shared ids 90–115 for a sound and a host chain, then a host chain's own rows, except those in
`host::chains::kNotInitialised` (the tempo, which the song writes).

param_table_check holds the effect params to the runtime: a curved param's neutral and curve are the instrument's for
the same param. It also checks each chain's init state: a lane for every param, the set's kind and its store.

## Controls

The gold knobs and the mod buttons read pages, not tables. An owner publishes its remote-controls pages
(`plugin::RemotePage`, `plugin`): per section (on the Deluge, a mod button), a page is a set of slots, each naming
the param a turn moves (a `ParamId` in the owner's `ENGINE` space), its `ParamKind`, and a `PressAction` with the
setting it steps. `ui::controls::page_of` (`src/ui/controls/page.h`) turns a published page into targets in the owner's
spaces; `SectionPages` holds the page the knobs are on, the section's cycle in `NEXT_PAGE` order, and the page each
group enters at. Any board's knobs come from the published records alone: `ui::controls::current_page` and
`section_pages` (`src/ui/controls/pages.h`) assemble the focused owner's pages from `PageSources`, which names the
publishers, the device facts, the `ui::controls::Board` and the host's reading of a chain's view. `current_page` builds the
current page alone, with no allocation, for a turn and the knobs' indicators; `section_pages` adds the cycle for a
press. Both read the owner's published `plugin::RemoteControls` record (`src/plugin/remote_controls_publisher.h`),
handed the owner's state from the model song; the app collects the records in `ui::scenes::bind::app_publishers`. A
publisher's `find` may serve pages its `get` does not list: the instrument's serves the sound's filter cycle on any
section.

`ui::controls::Board` (`src/ui/controls/board.h`) is what a board offers: its sections (mod buttons), its slots per section
(gold knobs), whether a slot presses, and its pad grid. `ui::controls::map_input` is the board's map from a `Physical`
control to the `Logical` section or slot the rules name; a control the board lacks drives nothing. The Deluge's profile
is `kDelugeControls` (`src/board_controls.hpp`), built from the board's own dimensions; its sections and slots are
numbered as the hardware numbers them, so the map is the identity. A page's section count, a mode panic and a MIDI
page's slots read the board, never a Deluge constant. `ui::controls::section_keeps_stutter` answers whether pressing a
section keeps a playing stutter running from the owner's published device pages, so the rule is the publisher's data.

An owner with no knobs has an explicit empty layout: `NoControlsFocus` (`src/ui/controls/knob_focus.h`) names a CV track,
a MIDI drum or a gate drum, its page is empty, its knobs turn nothing and its mod buttons choose nothing. It is not
the same as no focus (`std::monostate`): the focus still carries the track, drum and clip the view is on, and
`ui::controls::has_no_knobs` is true for both.

The settings a press steps or the song's compressor knobs turn are setting params (`effects::kSettingParams`, ids from
`effects::kFirstSettingId`, clear of both plugins' tables): each row carries `ParamFlag::Setting` and its file name.
The eight a press steps (the filter modes, the delay's type, ping-pong and sync, the sidechain's sync, the mod FX type)
are also `Stepped | Enum` and have a stepper (`effects::step_setting`); the six compressor rows are `Setting` only,
continuous, with no stepper. Settings have no storage of their own yet: a stepped setting is written by its row's file
name through `ui::controls::Sink::write_effect`, as a menu writes it, and a compressor knob's turn by its path.

`ui::controls::resolve_turn` and `resolve_press` (`src/ui/controls/resolve.h`) are pure: given the `KnobFocus`, the section's
pages and a slot, they return the one `Target` the control means: a `ParamWrite`, a `StepSetting`, a `SelectPage` or a
`HostCommand` (stutter, reverb preset, MIDI CC select). `NEXT_PAGE` moves within the pressed slot's group and takes
along every other slot still on the page's own param, so a slot the user mapped elsewhere stays where it is; from a
page the cycle lacks (a mod FX view its type has no param for) it moves to the group's first page after it.
`ui::controls::resolve_section` (`src/ui/controls/section.h`) answers a mod button: whether its owner's mode changes, the VU
meter toggles, the stutter ends, and the popup shows.

The gold knobs (`ui::scenes::services::ModKnobs`) resolve through these and apply each target through `ui::controls::Sink`,
reading values through `ui::controls::Facts` (`src/ui/controls/sink.h`, `facts.h`). The shell calls them while a menu is up;
the root views call the same object through `deluge::gui::ui::root_knobs` (`turn`, `push`, `mod_button`), which hands it
a `KnobPresentation` that shows each popup, indicator and blink as the view does. No other knob path remains: `View`
keeps no gold-knob code, and the engine classes hold no knob overrides. param-target-check and the scenes specs hold the
published pages to the engine's param layout.

The instrument's layouts are data beside its device pages (`src/instruments/classic/pages.h`): a sample row's mod
button 6 is `kSamplePages` (the device pages with the pitch on the lower knob of mod button 6), the FM knob swap is the
`kIntoFm` and `kOutOfFm` remap rows that `remap_for_mode` applies, and a wavetable claim's knobs are `wavetable_claimed`
and `wavetable_released`. `remap_for_mode` takes the sound's saved knobs, the synth mode it leaves and the one it enters;
the wavetable functions take the saved knobs and the oscillator (0 or 1) that claimed or released the wavetable. Each
returns the knobs the sound takes. `writeKnobPairs` (`controls_bridge.h`) writes them through the controls record
(`SetControls`, or both copies directly when it refuses), so the engine's knob array and the record stay equal.

Learned MIDI and MIDI follow reach params by address through the same library; the engine plays no learned knobs and has
no dispatch of its own. An owner a song does not hold carries its file's knobs (`model::KnobCarrier::loaded`)
until a song's table takes them. A learned knob is an entry of the song's mapping table (`project::MappingTable`): the
source it is learned to, the `OwnerParamTarget` it turns and whether it is relative. `ui::controls::dispatch_song_cc` moves
the song's knobs a CC is learned to; the host offers each output in play order, and `ui::controls::dispatch_output_cc` and
`ui::controls::dispatch_output_bend` move that output's knobs, a kit's rows' after its own, each before the output hears the
message itself, so a hit's take is made before the output reads its active clip. The outputs that play and a kit's sound
rows come from `ui::controls::Facts::playing_outputs` and `sound_rows`: an output with no active clip hears nothing.
`ui::controls::resolve_learned` turns a knob's target into the `ParamAddress` on the owner that plays it (a target outside
the owner's engine params moves nothing), and `ui::controls::move_by_cc` turns the knob through takeover and writes through
`ui::controls::Sink::write_param` with `Resolution::Learned` (`SetParamValue::Resolve::LEARNED`). As with a gold knob's
write, the take is made while the arrangement records and a missing cable is made; unlike a gold knob's write, no
instrument or drum is marked edited. The write keeps the default `Write::USER`, so it makes an undo step and records
automation. The app reaches the dispatch through `learnedCcToSong`, `learnedCcToOutput` and `learnedPitchBendToOutput`
(`io/midi/learned_dispatch.h`), defined with the binding host.

`ui::controls::TakeoverStore` holds each knob's `TakeoverState` by (owner, param, source), the key of its table entry, so a
relearn in place (`TakeoverStore::relearn`), a flipped relative flag and an unchanged re-index leave it where it is, and
a cloned output inherits it; it is dropped on a song change. `ui::controls::knob_pos_after` is the arithmetic of the four
takeover modes. The store allocates, so it lives on the app loop: the render never writes the mapping table, and the
writes it makes (forgets, arrivals and the copy half of a clone) wait in the held queue (`kPendingMappingOps`) for the
app loop to apply them to the table and the store together.

A learned knob's file element names its param by `ParamRef`; `decode_knobs` (`src/project/mapping_codec.h`)
resolves it through the owner's `ParamNaming::id_of`, then through `mod_knob_target`, which sends a knob on a volume to
the param the runtime uses, so the codec is the one place that rule lives.

MIDI follow resolves the same way: `ui::controls::resolve_follow` (`src/ui/controls/follow.h`) turns a CC and the followed
clip's `KnobFocus` (`midi::followFocus`, which reads `gui::knobFocusOfClip`: a kit's selected row unless the clip has
affect-entire) into the address, from the sound table or the global one, and refuses portamento on a kit row. A
followed CC moves its param through `ui::controls::move_by_cc`, as a learned knob's does, after cloning the clip the
arrangement records whether or not the CC follows anything; its position arithmetic is a gold knob's
(`src/ui/controls/knob_math.h`).

## Instrument-private rules

The instrument's patching (the rules of `deluge.instruments.classic.audio.matrix`, `src/instruments/classic/audio/matrix/rules.cppm`)
keeps each patched param's chain, curve, cable sum, neutral, reach and final-word format, set by typed id. They are not published: a host never sees how cables
combine.

A CV track's outputs follow its channel by one rule (`project::cv_play_modes`, `src/project/cv_mode.h`): on one,
gate 1 and CV 1's pitch; on two, gate 2 and CV 2's pitch; on both, gate 1 with gate 2 as its trigger and CV 1's pitch;
CV 2 carries its record's source (`cv2_source`), which a channel change sets to the channel's (aftertouch on both,
`cv_channel_modes`). The engine (`CVInstrument`) and what the render plays from the records use it alike.

## The arpeggiator's params

An arp's sixteen values (gate, rate, rhythm, sequence length, chord polyphony, ratchet amount, the probabilities, the
spreads) are its own params: one table, `note_devices::arp::params::kParams` (`deluge.note_devices.arp.params`, in
`src/note_devices/arp`), for every owner. A param is `ParamTarget{ParamSpace::ARP, id}` on a sound, a kit, a kit row,
or a MIDI or CV clip alike; at run time it is
`Kind::Arp` in the owner's `ArpParamSet` (`modulation/params/arp_param_set.h`), the last main collection of the owner's
`ParamManager` (a MIDI or gate kit row's and a CV clip's manager holds it alone, which counts as no main collection).
The owner's starting values differ only for a kit's own arp, whose gate starts fully open (`params::default_value`). The
engine plays a per-block snapshot of the set (`ArpeggiatorSettings::values`).
A sound's arp rate is its arp's `kRate` too, but the mod matrix computes the rate a sound's arp plays: its arp-rate
destination (`GLOBAL_ARP_RATE`) takes its base from the arp set (`Sound::matrixBlock`), adds its cables and applies its
curve, and an edit of the arp's rate repatches it (`ArpParamSet::notifyParamModifiedInSomeWay`). The instrument's row 54
(`arpRate`) is that destination only (`ParamFlag::DestinationOnly`): cables name it, and a plain `arpRate` (a learned
knob, a MIDI follow entry) names the arp's rate. Its slot in a patched set stays, unread, so the patched ids keep their
places. A menu item's patch destination is its binding's own
(`Binding::patch_destination`), so the arp-rate item patches to row 54 while it edits the arp's rate.
A knob may move an arp param on any owner: a MIDI knob is a song mapping to its `ParamTarget`, and a mod knob's target
(`ControllerMapping::target`, the sound's `ModKnob::target`) is the arp's `ParamTarget` too, saved by the arp's file name.
The instrument's knob pairs (`KnobPairs`) name the plugin's own params alone; `writeKnobPairs` keeps an arp knob its
change leaves alone, and a page puts it in its slot as it is (`sound_page`).
An arp in place (`ArpeggiatorSettings`) is its settings (`ArpSettings`: what its record holds, a value the render can
be handed whole) and what it generated as it played (`ArpGeneratedState`: the randomizer's locked values, the note
pattern), with the restart its next render takes; assigning the settings leaves what it generated alone.
Saves keep their attributes: a sound's and a kit's in its param block, a MIDI or CV clip's and a MIDI or gate row's on
its `<arpeggiator>` element (the unsigned values word + 2^31, `arp::word_of_field`).

## Not yet descriptor-driven

Display names (l10n, the menus), the codec's attribute names (`model/project_bridge/param_serialization.cpp`, grouped
by element), the identity enums and `Kind` in the model's API and the legacy views (the count above), edits and undo
by address, ModelStack, and a MIDI or CV arp's menu rows, which still edit its values as settings (the setting
projection writes them into the arp's set).
