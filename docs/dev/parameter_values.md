# Parameter value layers

Fixed parameters, MIDI CCs and patch-cable strengths each resolve their value from three layers. This document
describes where the layers live, how controls edit them, how they're saved and loaded, and what they cost.
Later sections cover the song's own baselines,
Reset Param Values,

## Background: parameters before the layers

Before this work, each parameter was one `AutoParam`: a single current value (`currentValue`), plus any automation
nodes, holding absolute values. Each clip owned a full, independent copy of its output's parameters, taken from the
preset when the clip was made or loaded. Nothing recorded which values had come from the preset.

### How it worked

- **Reading.** `ParamSet::getValue()` returned `AutoParam::getCurrentValue()`. Rendering, menus, knobs and indicators
  all read the value from the AutoParam.
- **Playback.** Reaching each node, playback wrote the automation's value into that same current value.
- **Editing.** Outside recording, a knob turn set the current value. On an automated parameter during playback, that
  was a live override lasting until the next node. While stopped, playback overwrote it when it next started.
- **Deleting automation.** The current value stayed wherever playback had left it.
- **Saving.** A song saved the current value, then each node's absolute value and position. A preset saved the
  current value.

### Pain points

| Pain point | Why it happened | Now |
| --- | --- | --- |
| Code needing a value had to reach into the AutoParam | It held the only value | Each layer can be read without an AutoParam (`getClipValueStorage(id)`, the owner's `getPresetValue()`), and rendering reads resolved values in one load |
| An automation curve couldn't be moved up or down as a whole | Nodes held absolute values, and a knob turn only overrode the curve until its next node | Nodes are offsets from the clip value, so changing the clip value shifts the whole curve without rewriting it |
| Automation irreversibly replaced the value the preset had given | Playback wrote the curve into the only value, so the value from before the automation was lost | The clip value is kept separately from the curve, and the preset's value separately again, as the owner's baseline. Automation never changes either |
| Deleting automation kept the value of the last node played | The current value stayed where playback left it | Deleting automation reveals the clip value from before the automation |
| A saved song's value depended on where playback was | Songs saved the current value, wherever the curve had taken it | Songs save the clip value, and the curve as offsets from it |
| The parameters of all clips of a track couldn't be edited together | Each clip owned its values independently, with no shared preset value | Each output or sound drum owns its baselines, and each clip holds only its offset from them |
| Nothing could restore a clip's values to the preset's | Nothing recorded which values had come from the preset | [Reset Param Values](#reset-param-values) restores the clip values to their baselines |

### Before and after

| | Before | After |
| --- | --- | --- |
| Values per parameter | One current value | A baseline, a clip value (the baseline plus an offset), and an automation offset |
| The preset's values | Copied into each clip, then forgotten | Kept by the output or sound drum, as baselines |
| Automation nodes | Absolute values | Offsets from the clip value |
| A knob turn on an automated parameter, outside recording | A temporary override until the next node | Sets the clip value, moving the curve with it |
| Automation playback | Overwrites the current value | Changes only the automation offset |
| Deleting automation | Keeps the last value played | Reveals the clip value |
| Reading a value | Through `AutoParam::getCurrentValue()` | Each layer directly; rendering reads resolved values |
| Song files | The current value and absolute nodes | A versioned string of the clip value and node offsets, and baselines saved with the output |
| The song's own parameters | One current value each | A song baseline, captured on load, with its own clip values |
| Returning to the preset's values | Not possible | Reset Param Values |

## The three layers

| Layer | Owner | Access |
| --- | --- | --- |
| Preset baseline | `ModControllableAudio` for audio owners (including sound drums); `MIDIInstrument` for CCs | `getPresetValue(...)`, `getPresetMidiValue(...)`, or `getPresetPatchCableValues()` |
| Preset + clip offset | `ClipParamValue` owned by a `ParamSet`, `MIDIParam`, or `PatchCable` | `getClipValueStorage(id)->getValue()` |
| Clip value + current automation offset | `AutoParamValue` in the lazily allocated `ParamNodeVector` | `AutoParam::getCurrentValue()` / `getAutomationOffset()` |

### Where each layer lives

| Values | Baselines | Clip values |
| --- | --- | --- |
| Fixed parameters | The audio output or sound drum, allocated in SDRAM on first use, out of the object | Each `ParamSet` |
| MIDI CCs | The `MIDIInstrument`'s CC array, allocated in SDRAM on first use | Each `MIDIParam` |
| Patch-cable routes | The audio output or sound drum's table keyed by route, allocated with its fixed baselines | Each `PatchCable` |
| Expression parameters | None | Each expression set |

- Rendering reads resolved values, not baselines, which is why baselines live in SDRAM. A baseline is read when a
  value changes outside playback, and by a curve whose cached evaluation is stale, e.g. on its first tick after a
  preset save moved the baseline under it.
- A kit captures separate baselines for its global effects and for each sound drum.
- A route absent from the preset has a zero baseline.
- A route a clip creates on its own starts at zero, as the clip played nothing without it. Drawing the automation
  overview reads a shortcut's route without creating it.

### Reading values

- `ParamSet::getValue()` returns the clip value when there are no automation nodes, and the evaluated automation
  value otherwise.
- Reading the clip or baseline layer doesn't need an AutoParam: every collection exposes `getClipValueStorage(id)`.
- `AutoParam` keeps the clip value's binding, and supplies its current value to the curve's runtime state when
  resolving automation.
- Offsets use signed 64-bit arithmetic, as the difference between `INT32_MIN` and `INT32_MAX` needs 33 signed bits.
  Consumers receive a clamped int32 value.

### When baselines change

- Baselines are established on load or on first binding.
- Ordinary clip edits, playback, clip-value undo and clip deletion leave them unchanged.
- A successful preset save makes its saved values the baseline (see [Saving a preset](#saving-a-preset)).

## Lifecycle

### Binding

A clip's values bind to their owner's baselines:

- when a preset manager is backed up;
- when a clip obtains its manager, or claims its output after loading;
- when a note row obtains its drum;
- when an output activates a clip which isn't bound to its existing baselines yet. A launch never allocates them.

Binding preserves the clip value, and recalculates its offset against the new owner's baseline.

### Cloning

- Cloning a parameter set rebinds its automation to the destination's clip values after the existing memcpy.
- A clone without automation keeps the source's effective value as its clip value.
- Recording an audio clip into the arrangement copies each value to the next clip at the loop, including any part
  past the parameter's range, so every repeat moves the same way with a later baseline change:
  - a repeat without automation takes the whole clip value of the clip before it, with the automation playing over
    that;
  - an automated repeat keeps its curve against its own clip value, taking the value the clip before it plays.

### Converting old files

- Converting an old file's values, such as an arpeggiator rate, a volume compensated for resonance, or aftertouch
  read as channel pressure, converts an automated parameter's clip value together with its nodes. Removing the
  automation then leaves the converted value.
- An old song's arpeggiator rate converts as it's read, like the other conversions, before its output takes a
  baseline from it:
  - a clip's own rate in `InstrumentClip::readFromFile()`;
  - a synth's, which may become the baseline, in `Sound::readFromFile()`.
- Each converts by its own arpeggiator settings. A clip which takes its rate from its synth or from another clip,
  without one of its own, notes whether that source converted it, and converts it only if its own settings need it
  and the source's didn't. Each clip records, while loading, whether its rate is converted, as its settings don't
  show it for a rate it took from its synth.
- Where the source converted a rate the clip's settings wouldn't have, the clip keeps the converted rate, which only
  an unsynced arpeggiator plays.

## Editing values

### Which layer a control edits

| Control | Edits |
| --- | --- |
| Gold knobs and parameter menus | The clip value, even when the parameter has a curve |
| Any control during live automation recording | The clip's automation |
| A held or selected pad, or another explicit region edit | That automation region |
| Automation editor encoders with no pad held or selected | As gold knobs |
| Learned MIDI controls and MIDI Follow | As gold knobs |
| Incoming expression, values received on a melodic track's MIDI input channel, performance pads | A live override |

- `ParamCollection` decides which layer a control edits.
- A menu editing a fixed parameter's clip value reads it with `ParamSet::getClipValue()`, so turning a knob starts
  from that value rather than the momentary automated one.
- Editing a clip value reads no automation nodes. The nodes, the current automation offset and interpolation stay
  intact, so playback follows the shifted curve.
- Undo records such an edit as the clip value alone (`ConsequenceClipValueChange`), whatever automation the parameter
  has. The edit changes no node, so its record copies none.
- Removing automation from an inactive MIDI clip updates its parameter state without sending its clip value to the
  active output.

### Deleting automation and undo

- Deleting automation clears its offset and reveals the clip value underneath.
- Undo snapshots the clip, effective and unclipped curve values, plus the node reference and the nodes.

### Automation nodes

- Each node stores a signed 56-bit offset from the clip value, in seven bytes after its interpolation flag
  (`ParamNodeOffset`). Arithmetic on offsets is 64-bit. Changing a clip value shifts the whole curve without rewriting
  the nodes.
- Interpolation works on those offsets and clamps only the resolved audible value, so a shifted ramp keeps
  progressing even beyond a parameter limit.
- Unbound temporary parameters and clipboard nodes use a zero reference, keeping the existing absolute-value paste
  behaviour across parameter types.
- Clipboard nodes hold whole, unclamped values, so a pasted curve past a parameter's range keeps its shape.
- Pasting over every node keeps the curve's current value, which lives with the nodes.
- Append and stolen-node operations translate between source and destination references to preserve their sound.

### Writing automation regions

- Writing a region over the whole loop, or recording into a loop shorter than the recorder's clearing window,
  deletes the automation, then sets the value, and notifies once the value is in place. A route left without effect
  isn't deleted with another cable moved under the value.
- The automation editor writes each pad's region once, then looks the route up again, as the write can delete it.
- The nodes it re-creates either side of an edited pad keep their whole values, which may lie past the parameter's
  range, as does the current value when it comes from one of them.
- Shortening a clip past all but one of a curve's nodes deletes the curve, and keeps the value playing as the clip
  value.
- Nudging a step onto the only other never leaves a curve without nodes: the single node holds the value the nudged
  step played, rather than exposing the clip value under the curve.
- Deleting arranger time keeps both passages it leaves as they played, to within one of rounding where a node now
  splits a ramp. See [The arranger's cut](#the-arrangers-cut) for the rule and how the nodes it needs follow from
  it.
- Undoing an insert of arranger time moves the nodes after it back (`ParamSet::removeInsertedTime()`), so a ramp the
  insert stretched plays as it did before. Cutting the time out instead would keep it stretched, as a cut keeps the
  passage before it.

## Persistence

### Preset files

- Sound and kit presets keep the existing format: each parameter attribute holds its effective value, and the file
  itself is the baseline.
- A MIDI preset writes its nonzero CC baselines in a `presetMidiValues` element, keyed `p` and the CC number, e.g.
  `p74`.
- Saving a preset omits the song's historical baseline, so loading it establishes its saved sound as a fresh
  baseline.

### Song files

Each parameter's whole state is one versioned string, so a loader never combines fields written at different times.
Older firmware doesn't read these strings, as with newer note data, so songs give community firmware 1.4.0 as the
earliest compatible firmware, and earlier firmware refuses to load them.

#### Format, version 1

```
string := "1:" value node*
value  := 8 hex digits                 (a value that fits in 32 bits)
        | "w" 16 hex digits            (a wider one)
node   := 8 hex digits value           (position, with bit 31 set if interpolated; offset)
```

- Values are two's complement.
- The first value is the unclamped clip value. Each node's offset is from the clip value, clamped as the parameter's
  own value is.
- A value which doesn't fit in 32 bits, such as a clip offset carried past the parameter's maximum, is written as
  `w` and 16 digits: `1:w0000000080000000`.

#### Tags and keys

| Written as | Holds |
| --- | --- |
| `layeredPatchedParams`, `layeredUnpatchedParams` | A clip's fixed parameters, one attribute each, keyed by `params::paramKeyForFile()` |
| `amountLayered` | A patch cable's string |
| `valueLayered` | A MIDI CC entry's string |
| `<name>Layered`, e.g. `pitchBendLayered` | An expression parameter's string |
| `presetPatchedParams`, `presetUnpatchedParams` | An output's fixed-parameter baselines, by parameter key, in decimal |
| `presetPatchCables` | An output's route baselines, by route name, in decimal |
| `presetPatchCablePolarities` | The polarity of each route baseline known to have one, by route name: `bipolar` or `unipolar` |
| `presetMidiValues` | An output's CC baselines, by `p` followed by the CC number, in decimal |

- `params::paramKeyForFile()` gives the name `paramNameForFile()` gives a parameter, and `tempo` for the song's
  tempo. A compile-time check ensures each parameter of a collection has a name of its own which maps back to it.
- A few keys differ from the legacy attribute names, because the legacy names depend on where the attribute is
  nested. For example, a sound's legacy `volume` attribute is the `volumePostFX` key, and `attack` in `<envelope1>`
  is `env1Attack`.
- A route is named by its destination parameter, then its sources from the nearest to the destination, joined by
  `.`, such as `lpfFrequency.lfo1` or `lpfFrequency.lfo1.envelope2`.
- The legacy parameter attributes aren't written in songs.

#### Writing

- Each string is written from a copy of the parameter taken before the parameter's first write, as writing can run
  playback and MIDI input.
- Copying a parameter to write announces no change (`UnannouncedParameterChanges`), so saving makes no collection
  resolve its render values again.
- A song saves each route's polarity from the cable whose curve it copies, before writing any of that route, so MIDI
  input run by the write can't pair one cable's polarity with another's strength.
- A song writes its route baselines' strengths and polarities from one copy of the baseline table, so MIDI input run
  by the write can't pair a route's old strength with its new polarity.
- MIDI input which would edit a parameter waits while a song is written, and is handled once it's written as if it
  had just arrived. See [MIDI input during a song save](#midi-input-during-a-song-save).
- Live input played into a clip, e.g. a CC a MIDI clip records, still applies at once, as each parameter is written
  from a copy taken before its first write.
- A route gone by the time it's written, e.g. cleared, is written as a route the clip lost, so the routes
  controlling its depth keep their curves. A depth route gone by then isn't written.
- A song keeps a route controlling the depth of a route a clip lost, e.g. one turned down to zero, under that
  route marked `absent`, which loads as no route and takes no cable, so its automation survives. A preset, which
  would load such a route as nothing, doesn't write it.
- Saving a song doesn't change the song baseline.

#### Loading

- A curve's current value isn't saved. Playback sets it from the curve, and a loaded curve starts at its value at
  the loop start.
- A MIDI clip's CC instead starts at its clip value, as the legacy format loads it. What an external synth last
  received is unknown, so the first playback start after loading which can send, e.g. with the output not muted,
  sends each automated CC's value, even one unchanged. That includes a CC read from a song saved before layers
  (`MIDIParamCollection::readLegacyParam()`).
- Nodes at or past the timeline limit a loader reads up to are dropped.
- Hex digits read in either case. The firmware writes upper case.
- A string which isn't version 1, or is cut short before its clip value, or whose clip value isn't hex, leaves the
  parameter as it was. A node whose position or offset isn't hex, or whose offset is out of range, ends the curve
  there. A saved value beyond 2^52 is rejected.
- A MIDI CC's string the firmware doesn't read leaves the CC as it was, including the value its automation plays, and
  doesn't make the first playback send it.
- Loading fails, rather than losing values, when there isn't memory to hold them:
  - a curve a loader can't hold every node of. Readers which return no error report it to the deserializer, which
    the load checks once the file is read;
  - a song whose song baselines can't be held;
  - a MIDI preset or song whose CC baselines can't be held;
  - a song whose synth baselines can't be held.

#### Missing baselines

- Every fixed parameter has a baseline. A loaded song names each one. One it doesn't name, as in a song saved before
  baselines, takes the value of the first clip bound to the output.
- A patch route or CC either is in the preset or isn't, so one a saved table doesn't name has none, which reads as
  zero.
- A route's baseline keeps its polarity too: the polarity of the first clip bound with the route, unless a preset
  save gives it the saved one. A song saves it in a tag of its own, which firmware reading only the strengths skips.
  A route whose polarity a song doesn't name, e.g. one saved before polarities were, takes that of the first clip
  bound with it. A song naming polarities before strengths, as an edited or regenerated file can, reads the same.
- If a song has no route or CC table, they're taken from the first clip, as for fixed parameters.
- Older files use their saved instrument or default values as the baseline, or the first associated clip's values
  if no instrument defaults were saved. Loading never rereads a preset file to guess a lost original baseline.
- MIDI vector relocation and patch-cable sorting rebind AutoParams to their moved clip values.

### Example: a synth's filter frequency

Each case shows one song as firmware before this change saves it ("before"), and as it's
saved now ("after"). The synth's preset sets `lpfFrequency` to `0x50000000`
(1342177280). Only the lines for that parameter are shown. Song files list output
definitions (`<sound>`) before clips (`<instrumentClip>`).

**1. Preset value only.** The clip leaves the filter where the preset has it.

Before: the clip holds the effective value, and nothing records that it's the preset's.

```xml
<sound name="SYNTH">
</sound>
<instrumentClip>
	<soundParams
		lpfFrequency="0x50000000" />
</instrumentClip>
```

After: the output holds the baseline, and the clip's value equals it, so the clip's
offset is zero.

```xml
<sound name="SYNTH">
	<presetPatchedParams
		lpfFrequency="1342177280" />
</sound>
<instrumentClip>
	<soundParams>
		<layeredPatchedParams
			lpfFrequency="1:50000000" />
	</soundParams>
</instrumentClip>
```

**2. Preset value and clip offset.** The clip turns the filter up to `0x60000000`.

Before: only the effective value is saved.

```xml
<instrumentClip>
	<soundParams
		lpfFrequency="0x60000000" />
</instrumentClip>
```

After: the baseline is unchanged, and the clip value is `0x60000000`. Loading binds it to
the baseline as an offset of `0x10000000`, so if the preset is saved again with another
frequency, this clip keeps its offset and moves with it.

```xml
<sound name="SYNTH">
	<presetPatchedParams
		lpfFrequency="1342177280" />
</sound>
<instrumentClip>
	<soundParams>
		<layeredPatchedParams
			lpfFrequency="1:60000000" />
	</soundParams>
</instrumentClip>
```

**3. Preset value, clip offset and automation offsets.** The clip also automates the
filter: at tick 0 it steps to `0x70000000`, and by tick 96 it ramps to `0x50000000`.
The song is saved with playback at tick 0.

Before: the current value, then each node's absolute value and position (bit 31 set if
the node is reached by a ramp). The clip value under the automation isn't saved.

```xml
lpfFrequency="0x7000000070000000000000005000000080000060"
```

| Part       | Meaning                                         |
|------------|-------------------------------------------------|
| `70000000` | current value, wherever playback was            |
| `70000000` | node value                                      |
| `00000000` | node position: tick 0, a step                   |
| `50000000` | node value                                      |
| `80000060` | node position: tick 96, a ramp                  |

After: the clip value, then each node's position and its offset from the clip value.

```xml
lpfFrequency="1:60000000000000001000000080000060F0000000"
```

| Part       | Meaning                                                   |
|------------|-----------------------------------------------------------|
| `1:`       | version                                                   |
| `60000000` | clip value                                                |
| `00000000` | node position: tick 0, a step                             |
| `10000000` | node offset: +`0x10000000`, so `0x70000000`               |
| `80000060` | node position: tick 96, a ramp                            |
| `F0000000` | node offset: −`0x10000000`, so `0x50000000`               |

The values played are the same. Deleting the automation after loading reveals the clip
value, `0x60000000`, and the curve moves with the clip value and the preset beneath it.

A real save shows the same change. `TEMPOTEST.XML`'s song tempo automation, saved before
and after:

```xml
tempo="0x0000BB8000002EE0000000000000177000000060"
tempo="1:00002EE0000000000000000000000060FFFFE890"
```

Before, the current value `0xBB80` comes first, then the nodes 12000 at tick 0 and 6000
at tick 96. After, the clip value is 12000, and the nodes are offsets of 0 and −6000.

### Saving a preset

After a successful instrument preset save, its saved values become the in-memory baseline.

#### What moves

| Saved with the preset | Values | Undo records |
| --- | --- | --- |
| The saved clip or drum row | Kept | Unchanged |
| Every other clip, drum row and backup of the owner | Keep their offsets and relative curves, so they move with the new baseline | Earlier edits shift by the same amount, so undoing one restores its earlier offset against the new baseline |

- The owner's backed-up managers, such as removed kit rows, are bound too, and gain any parameter the save adds to
  its clips.
- Saving a kit row as a sound preset rebases that drum the same way.

#### Routes and CCs

- Clips lacking a saved MIDI CC or patch route gain it with no offset, so it follows the baseline, even if the save
  doesn't move the baseline. An active clip's sound then recalculates its patching to the route, as when one is
  deleted.
- Routes in the baseline table which the preset didn't save, or saved at zero, get a zero baseline. As after any
  edit, a clip's cable is then removed only if its offset and automation are also zero; otherwise it keeps its
  offset. Backed-up managers drop such a route too.
- A preset holds, and records as the baseline, the strength rendering plays, so a layered value beyond the playable
  range is saved at the limit.
- A route controlling the depth of a route saved without strength loads as nothing, so the save records it at zero.
- A route the save creates in another clip takes the polarity written to the file, which the save records with its
  strength.
- A CC the saved clip lacks is saved at its baseline, and clips lacking it gain it too.

#### All or nothing

- A save checks that every manager has room for the routes it adds, counting the slots of the routes it clears
  there, and clears those before adding any.
- It allocates every MIDI CC a clip lacks before changing any baseline, so running out of memory changes none.
- Storage for every parameter is prepared first, and if that fails no baseline changes. The file is still saved and
  the error is reported.

#### The saved values

- Preset saving temporarily records the exact values serialized (16 bytes per entry on ARM, holding a route's
  polarity, plus array capacity), then releases the record. Automation advancing during SD IO therefore can't
  change the new baseline.
- Entries are keyed by collection address and parameter ID, not by the parameter's own address, because file IO
  runs the audio and MIDI routines, which can move parameter storage.

## Design rules

Each rule below is stated once, enforced in one place, and checked by a test written against the rule rather than
against the cases that broke it. A change touching one of these should keep its rule, not add a case to it.

### The arranger's cut

`AutoParam::deleteTime()`. The song's curve plays, over its infinite loop length (`AutoParamData::getOffsetAtPos()`):

- before its first node, the first node's value if that's a ramp, otherwise the last node's;
- between two nodes, the left one's value, or a ramp into the right one if that's a ramp. A ramp between two equal
  values holds still, as a step does;
- after its last node, the last node's value.

Cutting ticks `[start, end)` keeps each tick before the cut playing what it did, and each tick after it playing what
played `end - start` ticks later. The nodes that needs follow from the curve's shape at the cut's two edges, never
from comparing values after the change:

| Node | Where | When |
| --- | --- | --- |
| The end of a ramp running into the cut, at the value it reached | One tick before the cut | The node after the last one kept is a ramp from a different value, and that node isn't already there |
| The first node's value, as a step | 0 | Every node from the first is cut, the first was a ramp, and its value differs from the last node's |
| The value at the cut's far edge, as a step | The cut point | Unless a node is at the far edge, which becomes a step |

- A cut with no node in it needs nothing where the curve holds across it, or within the passage before the first
  node, so it allocates nothing there.
- The nodes cut become the nodes needed, and any more are reserved before anything changes. Without memory for them,
  the later nodes still move with the clips, and the curve keeps playing what it did before its first node and after
  its last. One passage at the cut gives way: the one after it, which runs on from the node before it, except where
  no node follows the cut. The step there is then the curve's last node, whose value the curve also plays before its
  first, so it stays, as the end of the ramp into the cut, which then ends at the cut point.
- Undoing an insert of time moves the nodes back (`ParamSet::removeInsertedTime()`) rather than cutting.
- Tested by `DeletingArrangerTimeKeepsBothPassagesAsTheyPlayed`, which checks every tick of 20 curves under 7 cuts,
  and the values after the last node, with memory and with the curves' node storage full, the full storage taking
  nothing from what the cut leaves after it, and `DeletingArrangerTimeAddsNoNodeItDoesntNeed`.

### MIDI input during a song save

`Output::SongWrite`. The write services MIDI input, so an edit applied partway would be saved or not by whether what
it edits was written yet, and the song wouldn't hold the state of any one moment. Gold knobs, encoders and buttons
already wait for the card routine to end.

- The write is `Song::writeToFile()`, after the save screen has collected any audio files: input before then applies
  as it arrives, before anything is written.
- While a song is written, a handler about to edit a parameter from MIDI input asks
  `Output::SongWrite::waitForParameterInput()` first, and stops there as if it had used the message: MIDI Follow's
  CC handler and learned knobs' CC and pitch bend handlers. The dispatch (`PlaybackHandler::midiCCReceived()`,
  `pitchBendReceived()`) brackets each message and keeps the raw message if a handler wanted it.
- An edit recording automation into a clip (`ParamCollection::recordsAutomation()`) doesn't wait: it records at the
  position it's made, and handled after the write a recorded sweep would lose its timing. It stays in that clip,
  which writes each parameter from a copy taken before its first write.
- Under arrangement recording that edit first clones the clip into the arrangement. A clip added to the
  arrangement while the song is written goes after the ones already there, and takes the next index
  (`Output::SongWrite::addArrangementOnlyClip()`): the clip instances already written name clips by index, and one
  added in front would leave an earlier passage naming the wrong clip. Arrangement recording's clones and the
  arranger's new and unique clips are added through it. Deleting a session clip with instances in the arrangement
  puts it in front of the arrangement's clips (`Song::removeSessionClip()`), as the song view does that and the save
  screen covers it while a song is written.
- Once the song is written, each message kept goes through the same parameter handlers, in the order received
  (`replayParameterInput()`): there's no imitation of the edit path to diverge from it. Live expression, MIDI thru,
  notes, MIDI Follow's mute and solo, MIDI learn and learned commands are handled as the message arrives and not
  again.
- The message is handled as it would have been as it arrived: what was decided then is kept with it, as playback
  moves on during the write. The clips which recorded it then are passed over; nothing it edits now records
  automation (`ParamCollection::recordsAutomation()`), as an edit which recorded didn't wait, so a count-in ending
  during the write doesn't turn a knob's edit into automation or lose it; and MIDI Follow's feedback filter keeps its
  verdict (`MidiFollow::isFeedbackEcho()`), so an echo it ignored isn't taken for an edit once its second has passed.
  Otherwise the message meets every check an edit makes against the state it then finds, e.g. MIDI takeover's
  pickup. Tested by `AKnobTurnedAsACountInEndsDuringASongWriteIsMadeOnce`,
  `ATempoKnobTurnedAsACountInEndsDuringASongWriteRecordsNothing`, `AClipDisarmedDuringASongWriteIsntEditedAgain` and
  `AMidiFollowEchoIgnoredDuringASongWriteIsntTakenForAnEditLater`.
- A learned knob edits its output's active clip, and a message which waited finds that clip when it comes back.
  If another of the output's clips was launched while the song was written, the edit is made in that one, as it
  would be for a message arriving then.
- A message learned to several parameters is kept if any of them waited, and goes to all of their handlers again.
  One which recorded made its edit as the message arrived, so it's passed over then
  (`Output::SongWrite::waitForParameterInput()`), rather than moved another step by a relative controller, whether
  or not its clip still records.
- Before a clip records an edit during the write, the edits earlier messages waited to make in it are made, in the
  order received, and passed over when those messages come back (`Output::SongWrite::makeHeldEditsFor()`). An edit
  made during a count-in comes before the automation recorded once it ends, as without a save: recorded after it, the
  automation is stored from the clip value it set, so setting that later would move the curve. Tested by
  `AnEditWaitingForAClipIsMadeBeforeTheClipRecordsDuringASongWrite`.
- A clip which recorded a message stands for the take arrangement recording made of it in recording it: when the
  message comes back, a learned knob finds the take as its output's active clip, and passes over it. Tested by
  `AnArrangementTakesFirstEditIsntMadeAgainForAKitWhichWaited`.
- The messages kept take 12 bytes each and the clips their handlers reached 4 bytes each, with a bit each for whether
  the message's edit in it has been made, 1,024 of each at most: about 16 KB, in one block allocated for the first
  message kept and freed once they're handled. Past that, or past 16 clips reached by one message, later messages
  are dropped and reported.
- Undo records are taken under the save screen for both: the input which waited (`Output::SongWrite::replaying()`)
  and the edits recorded as their input arrived (`recordingInput()`), which `ActionLogger` otherwise refuses there.
- `midiCCReceived()`, `pitchBendReceived()` and the dispatch to the parameter handlers are in
  `playback/parameter_input.cpp`, the lookup of learned commands in `playback/learned_commands.cpp`, and the learned
  knobs' handlers in `mod_controllable_audio_midi.cpp`, apart from the playback handler and the sound's audio
  processing. `tests/unit/instruments` sends through the firmware's synth, kit and audio output, built 32-bit.
- What a message does as it arrives, apart from editing a parameter, isn't done again when it's handled for an edit
  which waited: an instrument's own use of a CC, MIDI Follow's pass of it to an instrument, and a Track channel's
  mute and solo each check `Output::SongWrite::replaying()`. `tests/unit/instruments` has a test for each of the
  five checks.
- A kit passes learned pitch bend to each row's drum with the row, as it does a CC, so the drum's parameter is found
  in the row. Without the row it was looked up among the kit's own parameters, which have no patched set (E411).
- Up to 1,024 messages are kept, in SDRAM allocated by the first. Past that, later ones are dropped and an error
  shown once the song is written.
- Tested in `tests/unit/instruments`, through the firmware's instruments, by
  `EveryInstrumentsLearnedEditWaitsForASongWriteAndIsMadeOnce`, `EveryInstrumentPassesLearnedPitchBendOn`,
  `AMidiFollowFaderMovedAndReturnedDuringASongWriteEndsWhereItBegan`,
  `ARecordingSynthsEditIsntMadeAgainForAKitWhichWaited` and
  `AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers`, and a test for each of the five checks above.

### What a control shows

`ParamCollection::getValueToShow()`. Every control shows, and picks up from, the same value of a parameter:

- at a position a pad, region or held note selects, its automation's value there. The automation editor's is the
  middle of the pad selected in pad selection mode (`AutomationEditorLayoutModControllable::getSelectedPos()`), as a
  press there shows; elsewhere it's the region a held note selects (`View::modPos`);
- otherwise `getValueForFollow()`: the value playing of a clip playing its automation during playback, else the
  clip value a turn edits. A clip selected while another plays shows its clip value, not the last value its
  automation reached.

Its readers: the gold knob indicators (`View::setKnobIndicatorLevel()`), the automation editor's readout, LEDs and
pad values (`AutomationView::displayAutomation()`, `getAutomationParameterKnobPos()`), note locks' read of an
unlocked note, and MIDI Follow's pickup and feedback. Edits read the layer they edit (`getValueForControl()`).
Performance view isn't a reader: it sets the song's value playing, as live input does, and shows, turns from and
restores that value (`PerformanceView::getParameterValue()`), tested by
`PerformanceViewsSelectEncoderStepsAnAutomatedEffectOnEachDetent`. A route the clip lacks is
shown by `TheAutomationEditorCreatesARouteOnlyForAnEdit`.

### Only an edit creates a parameter

A route or MIDI CC is created by an edit. Looking one up to show it, or to find out about it, creates nothing:
created in the clip, it would take a cable slot there, and play and save there.

- Creation is asked for: `ModelStackWithThreeMainThings::getPatchCableAutoParamFromId()`,
  `Output::getModelStackWithParam()` and `AutomationView::getModelStackWithParamForClip()` create only with
  `allowCreation`, which defaults to false, and `MIDIInstrument::getParamForCC()` takes it. A new caller which doesn't
  ask creates nothing.
- What creates: a press writing a pad's region in the automation editor, a turn of its encoder on a selected or held
  pad, or a paste, each creating where it writes (`createParamForWrite()`), so not for a pad past the clip's end, held
  or as the right one of two selected, a turn which leaves the value where it was, or with nothing to paste; an edit
  without a pad, which looks the parameter up to create it: the gold knobs and the automation editor's encoder; and a
  learned knob's edit, which writes through `ParamCollection::setValueFromControl()`, so not a CC short of MIDI
  takeover's pickup value; created so, the route's undo record keeps its polarity. Live input, undo, templates and
  moving a MIDI CC's automation create through their own paths.
- What doesn't: drawing the automation editor's grid, overview and displays, selecting a pad, releasing one,
  shortcuts, copying, deleting and shifting automation, the knob indicators and the name of a knob's parameter, and
  the MIDI clip's CC searches (`getFirstUnusedCC()`, `doesAutomationExistOnMIDIParam()`, the CC a move takes
  automation from).
- So display treats a parameter with a collection as there, lane or not: the overview shows a MIDI CC the clip hasn't
  used as available, as it does a route the clip lacks, and the grid and readouts draw it unautomated at the value a
  turn edits. Two selected pads show that value at both ends. Selecting a pad of one still auditions the clip's other
  parameters at its step.
- Copying a parameter the clip lacks still empties the clipboard and says there's nothing to copy, and pasting
  with nothing copied says so, without creating it, from both of the editor's copy and paste shortcuts.
- Tested by `AGoldKnobCreatesARouteTheSoundLacksOnlyWhenTurned`, `TheAutomationEditorCreatesARouteOnlyForAnEdit`,
  `TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites`, `ALearnedKnobCreatesARouteOnlyOnceItPicksItsValueUp`,
  `SelectingAPadOfARouteTheClipLacksAuditionsTheClipsOtherAutomation` and
  `RedoingALearnedKnobsNewRouteRestoresItsPolarity`.

## Validation and costs

See [the parameter tests](../../tests/unit/parameters/README.md) for the CI-executable production-code tests.
Emulator A/B/C inspection uses layout offsets compiled from each revision, not assumed shared object layouts.

### Memory

| Item | Size on ARM | Notes |
| --- | --- | --- |
| `AutoParam` without automation | 8 bytes | Only its lazy curve pointer and clip-value binding |
| Clip value (`ClipParamValue`) | 12 bytes | Its offset, normally as the difference of two int32 endpoints |
| Curve runtime value | 24 bytes | The full-width offset, its cached base and result, and the baseline version it was evaluated against |
| `ParamNodeVector` | 104 bytes | Before allocator rounding, including the pointers to a ramp its collection holds |
| Automation node | 12 bytes | `ParamNodeOffset` packs the offset into 56 signed bits after the interpolation flag |
| Resolved render value | 4 bytes | One per fixed parameter, and one per patch cable slot |
| Preset-save record entry | 16 bytes | Plus array capacity, only while a preset saves |

- Detaching or rebinding saturated values can need more than 33 bits. A second pointer tag then stores a signed
  64-bit offset in the clip value's same two words, preserving the full unclamped value without growing the object.
  The zero-offset tag still gives a direct shared-baseline read.
- Automation playback state is allocated with the node vector, only when needed. The binding and standalone value
  stay with `AutoParam`.
- Offsets saturate rather than wrap.
- All parameter storage keeps the allocator's power-of-two size classes, so freed blocks can be reused by later
  allocations rather than fragmenting the heap.
- The collections a `ParamManager` sets up together (unpatched, patched and patch cable sets) share one allocation,
  as they're always moved and freed together. Expression parameters, which come and go separately, have their own.
- An unpatched set alone, e.g. a kit's, an audio clip's or the song's, keeps its resolved values (172 bytes) in a
  block of their own. The 920-byte set then stays in the 1 KB size class rather than taking a 2 KB block. One
  sharing a block with patched parameters keeps them in that block, after the set.
- Preset arrays and additional firmware code still consume memory. Emulator A/B measurements must include those
  costs as well as heap allocations. Hardware rendering performance needs separate verification before release.

### Cloning and undoing curves

- Cloning copies curve data into independent storage. `AutoParam::cloneFrom()` resets interpolation increments and
  override timing; `AutoParam::beenCloned()` clears override timing.
- Undo swaps curve ownership while keeping the owning parameter's clip binding and live interpolation and override
  context.

### Evaluating curves

- A curve reuses its evaluated value while the global baseline version (`parameter_baseline_epoch`) is unchanged, so
  automation ticks and render reads of automated parameters don't read the clip or baseline layers. Nor do
  playback's node events and changes of play position, which take the base the curve was evaluated against
  (`getNodeBaseForPlayback()`).
- `ClipParamValue` edits, binding changes and baseline writes advance the version. Code that writes baseline storage
  directly must call `parameterBaselinesChanged()`.
- A control edit of a clip value is the exception, since only its own parameter reads it.
  `ParamCollection::setValueFromControl` writes it with `setValueForOwner()`, and the collection's
  `clipValueChanged()` updates just that parameter's curve, held ramp and resolved value, or, in a MIDI CC
  collection, which holds no resolved values, just the CC's curve. Turning a knob therefore doesn't make every curve evaluate
  and every collection resolve again.
- Attaching, copying or structurally editing a curve marks its evaluation as unchecked, so an emptied curve reads as
  unautomated.

### Resolved render values

Rendering reads resolved values rather than the layers. Each fixed parameter set keeps one int32 per parameter, and
each patch cable set one unclamped strength per cable slot, holding the value its parameter resolves to through
the automation summary.

- A second global version, `parameter_value_epoch`, advances whenever any parameter value may have changed:
  - every baseline change;
  - every curve or standalone value change;
  - gaining or losing a curve, or an automation summary bit;
  - `setupPatching()`.
- A render read whose collection was resolved at an older version first resolves the whole collection again.
  Otherwise a render read is one load.
- Playback doesn't advance the version for the parameters it moves. A tick writes the parameter's resolved value
  directly, and the collection playback loops (`processCurrentPos`, `setPlayPos`, `grabValuesFromPos`) hold a
  `ParameterPlaybackScope` naming the parameter they advance and its resolved value, so its changes are written
  there instead of announced.
- A live input, e.g. MPE, a learned CC or an expression returning to zero, changes one parameter the same way
  (`AutoParam::setLiveValue()`): an unautomated clip value through `setValueForOwner()` and the collection's
  `clipValueChanged()`, otherwise within a `ParameterPlaybackScope` naming the parameter's resolved value. So
  continuous pitch bend doesn't make every playing track's collections resolve again.
- Any other value change, including one made during a notification from the loop, is announced. Code that changes
  a curve or standalone value must do so through the `AutoParamData` mutators, which announce or record the
  change.
- So while a song plays without edits, nothing is resolved again, and an edit costs one resolution of each
  collection that renders afterwards.
- Building with `PARAMETER_RESOLVED_VERIFY` defined checks every resolved read against the layers, and counts
  reads, mismatches, version changes and resolutions in global variables for emulator inspection. A read of a
  parameter whose ramp its collection holds is counted (`parameterVerifyHeldReads`) and left alone, as resolving it
  would store the ramp back into its curve: each tick checks a held ramp against its curve instead, for the slots
  it's held in, the step it advances by and the value it advanced from. The host tests
  built this way (`-DPARAMETER_TESTS_RESOLVED_VERIFY=ON`) fail if any read mismatched. On the emulator, a firmware
  built this way played 8 of the problem songs as saved and 2 while a knob turn was recorded, with no mismatch.

### Held ramps

A curve's memory is separate from the arrays that rendering reads, so it's rarely in cache when playback next
advances it.

- While a bound, current curve ramps by a 32-bit step per half tick and stays below its limits, its collection
  holds the ramp: the parameter's resolved render value is its current value, and a step array, indexed like the
  render values, holds its step. Ticks then advance only the render value.
- The step array is allocated when the collection first has automation: when a parameter gains its first node, when
  automation is read from a file, and when a clone copies it. Ticks run while rendering, so they don't allocate it.
  If the allocation fails it isn't tried again, and the collection's curves advance without held ramps. A tick
  still allocates it for a collection which gained automation some other way, so no path has to be covered for
  playback to be right.
- The curve records where its ramp is held. Its offset is brought up to date (the held value minus the base it was
  evaluated against) whenever anything else obtains the curve through `LazyParamNodeVector::get()`. Node queries,
  which don't involve the value, leave the ramp held.
- Patch cable sets store held ramps before moving cables between indices.
- A collection's tick loop only advances held ramps if no baseline has changed since its previous tick. Otherwise
  each parameter takes the general path, which stores the ramp and evaluates the curve again.
- Only collections with automation pay for the step array: 4 bytes for each parameter or cable slot, so 220 bytes
  for a sound's fixed parameters, 172 for an unpatched set and 128 for a patch cable set, each in a 256-byte block.

### Notifications

- Playback ticks pass the value they produced to `ParamCollection::notifyParamValueModified`, so a notification
  doesn't read the layered value again in each collection layer.
- Other callers use `notifyParamModifiedInSomeWay`, which removes the automation offset of a parameter that lost
  its automation, then reads the new value once.

### Code placement

- Code that runs only on load, save, clone, undo/redo or a user edit runs from SDRAM, leaving internal RAM for the
  audio path.
- The linker script places serialization there, as it does GUI code: any function named `*ToFile` or `*FromFile`,
  or taking a `Serializer` or `Deserializer`. Other such code is marked `PLACE_SDRAM_TEXT`.
- `PLACE_SDRAM_TEXT` must never be used on code that can run while rendering.

## Song baselines

### Owner and capture

- The song's `GlobalEffectableForSong` owns its baseline.
- New songs capture their initialized values. Loaded songs capture their saved, resolved song values after loading
  and migration, so each load establishes a fresh baseline.
- Song value offsets become zero, except for hidden overshoot kept by the saved string.
- Song parameters are saved as strings like any clip's. Historical song baselines aren't saved.

### Automation

- Song automation stays relative to the independent song value, except tempo automation, which holds absolute
  tempos. Changing the tempo value never moves it.
- Leaving arrangement playback clears the current automation offset and reveals the song value, including edits or
  resets made during playback.
- Loading a song clears it too, as the song loads into session playback. The tempo then follows the clock the file
  saved.

### Tempo and the clock

| Change | Effect |
| --- | --- |
| A tempo edit | Sets the value of unautomated tempo. Like any live input, it overrides automated tempo until the next node, or records it. |
| Tap tempo, or tempo taken from an audio clip | Sets the clock exactly. The value of unautomated tempo follows. |
| Tempo undo or redo | Restores the value together with the timer period. |
| A reset which changes the tempo value | Leaves tempo automation's absolute tempos unchanged and forces a clock refresh. Otherwise an exact tapped clock is kept. |
| Leaving arrangement playback | Refreshes the clock unless it already plays the song tempo, so an exact tapped clock is kept. |
| Removing song tempo automation | Refreshes the clock immediately, so the value applies even while playback is stopped. |

- A clock set by a tempo edit, tap tempo, an audio clip or undo keeps playing over automated tempo until the
  automation's value next changes.
- Clock-facing reads clamp a nonpositive tempo, which only a damaged file could hold, to 0.01 BPM, without altering
  stored curves.

## Reset Param Values

### What it resets

For users, see [Reset Param Values](../menus/reset_param_values.md).

The Actions menus of sounds, kits, audio clips, MIDI instruments and the song offer **Reset Param Values**, with
the same confirmation UI as Reset Settings. Cancel leaves all values untouched.

- Confirm restores the clip-value layer to its baseline, without changing relative automation nodes, the current
  automation offset or interpolation state.
- Outside the song menu, it applies to the parameter manager being edited: the current clip, or the selected drum.
  It doesn't reset other clips sharing the output.
- Song Actions applies only to song parameters.
- It's a parameter-value reset, not a reload of sample files, oscillator types or other preset configuration.
- It includes MIDI CCs and patch strengths. It removes new unautomated routes whose baseline strength is zero, and
  recreates missing baseline routes when there's capacity. Automated routes keep their curves, even with a zero
  clip value.
- Expression parameters have no baseline and are excluded.

### When it's refused

A reset is refused before any value changes:

- when it couldn't be undone, for lack of memory or while recording the arrangement;
- without memory for the baselines it resets to;
- when its baselines may hold edits: they were taken after an earlier bind failed for memory, e.g. setting up a new
  song or loading a MIDI clip. Until a preset save sets them all again, Reset refuses them. A clone of the output,
  e.g. one an audio overdub creates, takes whether its baselines may be late, and marks them late when it can't
  hold them.

### Undo

- A reset is one undoable action. Every value it changes is snapshotted first, and a snapshot must hold every
  automation node.
- Undo deletes a route or CC the reset recreated, and restores the polarity of a route it deleted.
- Undoing a song reset which changed the tempo also restores the tempo clock. One which left the tempo alone doesn't
  touch the clock, as tempo automation may have moved it since.
- The clock, and the tempo it caches from the automation, are restored once the rest of the action, including the
  tempo's value and curve, has reverted (`Consequence::actionReverted()`), in either direction.

## Control access boundary

### Control API

Normal parameter controls call `ParamCollection::getValueForControl(id, context)` and
`setValueFromControl(value, parameterContext, position, length)`. The context needs a parameter ID and collection,
not an AutoParam pointer.

| Edit | Selects |
| --- | --- |
| A nonzero region length with a timeline | An explicit automation edit |
| Recording, or expression | Live automation input |
| Any other | The clip value |

- Unchanged clip values return before the dispatcher resolves AutoParam.
- Changed clip-value edits still access automation, for undo and effective-value notifications.
- Automation drawing in the editor calls `setValueForRegion` explicitly. Empty regions are skipped, including
  endpoint remainders at the smallest zoom, so drawing can't fall through to clip-value editing.
- Fixed, MIDI and cable reads share the production `readControlValue` operation. Baseline and clip reads don't
  dereference AutoParam, and MIDI reads don't create missing CC entries.

### Render API

Audio rendering uses a separate read-only API, reading the resolved values described under
[Resolved render values](#resolved-render-values). Patching reads cable strengths with
`PatchCableSet::getStrengthForRender`.

| Route | For | Cost |
| --- | --- | --- |
| `ParamManager::getPatchedValueForRender`, `getUnpatchedValueForRender` | Isolated reads | Checks the value version, then one load |
| `patchedRenderValues()` or `unpatchedRenderValues()` once, then the returned reader's `get()` | Repeated reads within a render operation | One load |

- Only ParamManager can construct a `ParamRenderValues` reader, pairing the set with its own automation summary.
- The reader brings the set's resolved values up to date when it's made, then reads them directly, and playback
  keeps them current. So it mustn't be kept across any other parameter value change, nor across collection
  replacement, cloning or song loading.
- The resolved values live in the `ParamCollection` base, so these reads need only `param_render_values.h`.
- Render readers must not be used to choose which value a control edits. That decision belongs to the control API.

### AutoParam access

- AutoParam privately inherits `AutoParamData`, so its node vector and playback state change only through
  AutoParam's own operations: evaluated reads, scalar inspection, serialization, curve editing such as
  `setValueForRegion()` and `deleteAutomation()`, and the setup, ownership and playback operations its owners use.
- Ordinary parameter controls use ParamCollection rather than AutoParam's live setters.
- `nodeAt()` returns `const ParamNode*`. Node counts, searches and allocation identity expose no mutable vector or
  playback-state pointer.
- `AutoParamData` contains the independently owned data algorithms from `auto_param_value.cpp` and
  `auto_param_storage.cpp`. AutoParam returns only `const AutoParamData&` from `data()`, so a caller can't convert a
  live AutoParam to mutable data or use that view to edit nodes.
- Standalone data objects remain usable for production data operations and unit tests. Tests exercise these exact
  production implementations, not copies, and have no test-only friendship. MIDI tests exercise the real owning
  entry and vector APIs for loading, playback and cleanup.
- C++ assertions check the inaccessible constructors, private setters, immutable live data view and hidden node
  storage.
- The interfaces contain only transient references and inline forwarding methods. They add no per-parameter fields
  or virtual dispatch, and compile-time size and layout assertions keep AutoParam's two-pointer representation.
- As elsewhere in the firmware, these boundaries don't defend against deliberate `const_cast` or
  `reinterpret_cast` misuse, or against independently modifying an owner's ClipParamValue.
