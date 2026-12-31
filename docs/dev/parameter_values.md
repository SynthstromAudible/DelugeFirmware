# Parameter value layers

Fixed parameters, MIDI CCs and patch-cable strengths each resolve their value from three layers. This document
describes where the layers live, how controls edit them, how they're saved and loaded, and what they cost.
Later sections cover the song's own baselines,
Reset Param Values,
Track Link, which edits a baseline shared by every clip of an output,
and the issues deliberately left for later.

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
| The parameters of all clips of a track couldn't be edited together | Each clip owned its values independently, with no shared preset value | Each output or sound drum owns its baselines, and with [Track Link](#track-link) an edit changes the baseline every clip shares |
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
| Editing every clip of a track | One clip at a time | One edit of the shared baseline, with Track Link |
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
- With Track Link enabled, normal edits change the shared baseline, and linked-edit undo restores its previous
  value (see [Track Link](#track-link)).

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
  past the parameter's range, so the next repeat starts where the last one ended:
  - a repeat without automation takes the whole clip value of the clip before it, with the automation playing over
    that, where that plays the same. Where it doesn't, e.g. automation lowering a value pushed past the range, it
    takes the value playing;
  - an automated repeat keeps its curve against its own clip value, taking the value the clip before it plays.
- A later shared edit then moves an unautomated repeat as it moves any unautomated clip. A repeat whose curve plays
  over a clip value clamped at the range's end doesn't move until that value comes back into range, so the two can
  differ. Only a clip value is saved for an unautomated repeat, which can't hold that two-stage clamp.
- Cloning a clip's routes copies every route's curve, including one patching can't use now, e.g. one controlling
  the depth of a route a linked clear removed.
- Such a dormant curve is still repeated, trimmed, shifted and appended with the clip's other curves. One an edit
  has flagged as automated since, e.g. by undoing the deletion of the clip's automation, is visited once, with the
  flagged cables.
- Restoring a dormant curve's primary route during playback takes the curve up from the live play position, as
  starting playback does, and schedules its next node at once. The live position can be past the last event the
  clip processed.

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
- A conversion which depends on the whole owner, such as an old `WARBLE` LFO's depth or the level of an old `WARBLE` or
  `DIMENSION` mod FX, waits until the file is read. Reading sets a bit in `ModControllableAudio::legacyConversions`,
  and clears it if the file has the version written since (`modFXVersion`). `Song::convertLegacyParams()` then takes
  every owner with a bit set, and:
  1. detaches all its clips' and backed-up parameters from the baseline, so each holds full values again;
  2. converts each with `convertLegacyParams()`, and the baseline with `convertLegacyPresets()`;
  3. binds them to the converted baseline again, and clears the bits.
- The song's own effects convert the same way, but their baseline is only bound at the end of
  `Song::readFromFile()`, so there's nothing to detach.
- Converting the baseline alone, and leaving the clips' offsets to follow it, isn't enough for a volume. Its knob is
  square-law, so the same offset is a different number of dB at another volume: a clip quieter than the baseline would
  be raised too far, and a fade would no longer reach silence. So `shiftParamVolumeByDB()` moves the clip's value and
  each node by the same dB. A clip also converts by its own feedback, as the old level depended on it.
- To add another conversion, take the next bit, set it while reading, and handle it in the same two functions.

## Editing values

### Which layer a control edits

| Control | Track Link off | Track Link on |
| --- | --- | --- |
| Gold knobs and parameter menus | The clip value, even when the parameter has a curve | The output's shared baseline |
| Any control during live automation recording | The clip's automation | The clip's automation |
| A gold knob turned while holding note pads, for a parameter local to a synth's voices | A lock on those notes | A lock on those notes |
| A selected automation pad, another held pad, or another explicit region edit | That automation region | That automation region |
| Automation editor encoders with no pad held or selected | As gold knobs | As gold knobs |
| Learned MIDI controls and MIDI Follow | As gold knobs | As gold knobs |
| Incoming expression, values received on a melodic track's MIDI input channel, performance pads | A live override | A live override |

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
- MIDI input which would edit a parameter waits while a song is written, and is handled once it's written as if it had
  just arrived. See [MIDI input during a song save](#midi-input-during-a-song-save).
  - The exception is a knob turned during a record count-in with Track Link on: it changes the track's baseline as the
    clip starts recording. The song is still written with the baselines as they were when the save began, except for
    that clip.
- Live input played into a clip, e.g. a CC a MIDI clip records, still applies at once, as each parameter is written
  from a copy taken before its first write.
- A route gone by the time it's written, e.g. cleared, is written as a route the clip lost, so the routes
  controlling its depth keep their curves. A depth route gone by then isn't written.
- A song keeps a route controlling the depth of a route a clip lost, e.g. to a linked clear, under that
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
- It allocates every MIDI CC a clip lacks before changing any baseline, making room for all the saved CCs in every
  clip before creating any, so running out of memory changes none.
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
it edits was written yet, and the song wouldn't hold the state of any one moment. An edit of a shared baseline would
leave clips written before and after it disagreeing. Gold knobs, encoders and buttons already wait for the card
routine to end.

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
- With Track Link on, a knob turned during the count-in changes the track's baseline as the clip starts recording, as it
  would without a save. The clip then records its automation against the new baseline.
  - **The song is saved as it was when the save began.** Before the baseline changes, the save keeps its old value
    (`Output::SongWrite::keepBaselineBeforeChange()`). It writes that old value for the baseline (`baselineToSave()`),
    and each clip's value as the old baseline plus the clip's offset (`clipValueToSave()`, from `AutoParamSnapshot`).
  - **The clip that recorded is the exception**, and so is the take arrangement recording makes of it. Its automation
    was recorded against the new baseline, so it's saved with the value it plays (`Output::SongWrite::ClipBeingWritten`,
    set by `Clip::writeToFile()`).
  - **Limits.** Only a parameter the track already has a baseline for can change this way, and a save keeps at most 32
    baselines. A turn that would create or clear a route is refused, as before: that turn is lost and an error shown,
    but the recording still records, creating the route in that clip if it needs one.
  - **With Track Link off**, the same turn changes only the clip, so it's always made.
  - Tested by `KnobsTurnedDuringACountInAsASongSavesAreTheSameWithTrackLinkOffAndOn`. It turns knobs on ten parameters
    of a synth, a kit and an audio output while the writer runs the card routine, then loads the song back.
- A MIDI clip's baselines can't change while a song is written.
  - With Track Link on, the gold knobs edit a MIDI track's baselines: in the clip view, and in the automation editor
    with no pad selected. A gold knob's turn is held while the card routine runs, as it does for the whole save, and
    made once it ends (`interpretEncoders()`). The automation editor's pads wait the same way.
  - MIDI input reaches a MIDI clip's CCs only as a live value (`MelodicInstrument::processParamFromInputMIDIChannel()`),
    through the output's own input channel or MIDI Follow. MIDI Follow's parameter handler
    (`MidiFollow::handleReceivedCC()`) passes over MIDI and CV clips, and knobs are learned only to audio outputs.
  - A live value edits only its clip, with Track Link on or off: the clip value of a CC without automation, the curve's
    value until its next step while it plays, its automation while it records, or a held region.
  - It edits no baseline, so it doesn't wait: it applies as it arrives, and the clip's CC is written from a copy taken
    before its first write. The MIDI output's baselines are written as they are.
- A clip which recorded a message stands for the take arrangement recording made of it in recording it: when the
  message comes back, a learned knob finds the take as its output's active clip, and passes over it. Tested by
  `AnArrangementTakesFirstEditIsntMadeAgainForAKitWhichWaited`.
- What's kept takes one block of about 16 KB, allocated for the first message kept and freed once they're handled:
  - the messages, 12 bytes each, 1,024 at most;
  - the clips their handlers reached, 4 bytes each, with a bit each for whether the message's edit in it has been made,
    1,024 at most;
  - the baselines changed as clips began recording, 12 bytes each, 32 at most.
  - Past those, or past 16 clips reached by one message, later messages are dropped and reported.
- Undo records are taken under the save screen for both: the input which waited (`Output::SongWrite::replaying()`)
  and the edits recorded as their input arrived (`recordingInput()`), which `ActionLogger` otherwise refuses there.
- `midiCCReceived()`, `pitchBendReceived()` and the dispatch to the parameter handlers are in
  `playback/parameter_input.cpp`, the lookup of learned commands in `playback/learned_commands.cpp`, and the learned
  knobs' handlers in `mod_controllable_audio_midi.cpp`, apart from the playback handler and the sound's audio
  processing. `tests/unit/parameters` and `tests/unit/instruments` send through them to the firmware's synth, kit and
  audio output, built 32-bit (`tests/unit/firmware`).
- What a message does as it arrives, apart from editing a parameter, isn't done again when it's handled for an edit
  which waited: an instrument's own use of a CC, MIDI Follow's pass of it to an instrument, and a Track channel's
  mute and solo each check `Output::SongWrite::replaying()`. `tests/unit/instruments` has a test for each of the
  five checks.
- A kit passes learned pitch bend to each row's drum with the row, as it does a CC, so the drum's parameter is found
  in the row. Without the row it was looked up among the kit's own parameters, which have no patched set (E411).
- Up to 1,024 messages are kept, in SDRAM allocated by the first. Past that, later ones are dropped and an error
  shown once the song is written.
- No other edit can change a linked baseline while a song is being saved. The one exception is a knob turned during a
  record count-in, made as the clip starts recording (above). Any other is refused, rather than splitting the clips.
- Tested by `MidiInputDuringASongSaveEndsAsAfterIt`: for each scenario earlier designs got wrong, the input changes
  nothing the song saves during the write and ends exactly as the same input sent after it. The XML tests check the
  file, and `AClearSentDuringASongSaveAfterAFailedBindRemovesTheRoute`,
  `MidiInputHandledAfterASongSaveIsRecordedForUndo`, `MidiInputPastWhatASongSaveKeepsIsDroppedAndReported`,
  `ALinkedEditReachingTheSetterDuringASongSaveIsRefused` and `AnEditRecordingAutomationDuringASongSaveAppliesAtOnce`
  the rest. `tests/unit/instruments` tests it through the firmware's instruments, e.g.
  `EveryInstrumentsLearnedEditWaitsForASongWriteAndIsMadeOnce` and
  `AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers`, with a test for each of the five checks above.

### What a control shows

`ParamCollection::getValueToShow()`. Every control shows, and picks up from, the same value of a parameter:

- at a position a pad, region or held note selects, its automation's value there. The automation editor's is the
  middle of the pad selected in pad selection mode (`AutomationEditorLayoutModControllable::getSelectedPos()`), as a
  press there shows; elsewhere it's the region a held note selects (`View::modPos`);
- otherwise `getValueForFollow()`: the value playing of a clip playing its automation during unlinked playback,
  else the layer a turn edits, the clip value or, with Track Link, the shared baseline. A clip selected while
  another plays shows its clip value, not the last value its automation reached.

Its readers: the gold knob indicators (`View::setKnobIndicatorLevel()`), the automation editor's readout, LEDs and
pad values (`AutomationView::displayAutomation()`, `getAutomationParameterKnobPos()`), note locks' read of an
unlocked note, and MIDI Follow's pickup and feedback. Edits read the layer they edit (`getValueForControl()`).
Performance view isn't a reader: it sets the song's value playing, as live input does, and shows, turns from and
restores that value (`PerformanceView::getParameterValue()`), tested by
`PerformanceViewsSelectEncoderStepsAnAutomatedEffectOnEachDetent`. Tested by
`EveryControlShowsWhatATurnEditsOrTheValuePlaying` and `ARouteTheClipLacksShowsTheValueATurnEdits`, and through the
automation editor by `TheAutomationEditorCreatesARouteOnlyForAnEdit`.

### Only an edit creates a parameter

A route or MIDI CC is created by an edit, which with Track Link creates it in every clip sharing the output or none.
Looking one up to show it, or to find out about it, creates nothing: created in one clip, it would take a slot there,
play and save there alone.

- Creation is asked for: `ModelStackWithThreeMainThings::getPatchCableAutoParamFromId()`,
  `Output::getModelStackWithParam()` and `AutomationView::getModelStackWithParamForClip()` create only with
  `allowCreation`, which defaults to false, and `MIDIInstrument::getParamForCC()` takes it. A new caller which doesn't
  ask creates nothing.
- What creates: a press writing a pad's region in the automation editor, a turn of its encoder on a selected or held
  pad, or a paste, each creating where it writes (`createParamForWrite()`), so not for a pad past the clip's end, held
  or as the right one of two selected, a turn which leaves the value where it was, or with nothing to paste; an edit
  without a pad where it isn't linked, which looks up without creating first (`Output::linkedEditCreatesRoute()`): the
  gold knobs and the automation editor's encoder; and a learned knob's edit, which writes through
  `ParamCollection::setValueFromControl()`, so not a CC short of MIDI takeover's pickup value; created so, the route's
  undo record keeps its polarity. Edits of the parameter's value, e.g. linked ones, live input, undo, templates and
  moving a MIDI CC's automation, create through their own paths.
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
- Tested by `ShowingARouteTheClipLacksLeavesItsSlotFree`, `AGoldKnobCreatesARouteTheSoundLacksOnlyWhenTurned`,
  `TheAutomationEditorCreatesARouteOnlyForAnEdit`, `TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites`,
  `ALearnedKnobCreatesARouteOnlyOnceItPicksItsValueUp`,
  `SelectingAPadOfARouteTheClipLacksAuditionsTheClipsOtherAutomation` and
  `RedoingALearnedKnobsNewRouteRestoresItsPolarity`; the linked gold knob's by
  `AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit`.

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
| Patch-route baseline | 8 bytes, plus 2 bits | Route ID and strength, and its polarity if known. 32 per audio output or sound drum, with its fixed baselines |
| Preset-save record entry | 16 bytes | Plus array capacity, only while a preset saves |
| Clip value undo record (`ConsequenceClipValueChange`) | 64 bytes | An edit or reset of a clip value alone, copying no curve. A route's polarity fits in its padding |
| Parameter undo snapshot (`ConsequenceParamChange`) | 96 bytes | Plus a copy of the curve, 104 bytes and 12 a node, for an edit of automation |
| `PatchingReservation` | About 800 bytes per patch cable set | Only until the operation which reserved it ends |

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
the automation summary. A patch cable set also keeps the rest of what rendering needs of each cable, 4 bytes a slot
(`CableRoute`): its source, how its polarity converts the source, and where its depth is.

A sound also keeps what each of its voices' parameters comes to with no cables (`UnpatchedValues`), so that starting a
voice needn't work them out again. Each is kept with the resolved value it's for and compared with it when a voice
starts, so nothing has to say when it goes out of date.

- A second global version, `parameter_value_epoch`, advances whenever any parameter value may have changed:
  - every baseline change;
  - every curve or standalone value change;
  - gaining or losing a curve, or an automation summary bit;
  - setting a cable's polarity (`CablePolarity`);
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
  built this way played 8 of the problem songs as saved, 2 while a knob turn was recorded and 2 with Track Link
  edits: 143 million reads were checked and held ramps ticked 131 thousand times, with no mismatch.

### Held ramps

A curve's memory is separate from the arrays that rendering reads, so it's rarely in cache when playback next
advances it.

- While a bound, current curve ramps by a 32-bit step per half tick and stays below its limits, its collection
  holds the ramp: the parameter's resolved render value is its current value, and a step array, indexed like the
  render values, holds its step. Ticks then advance only the render value.
- The step array is allocated when the collection first has automation: when a parameter gains its first node, when
  automation is read from a file, and when a clone copies it. Ticks run while rendering, so they never allocate it
  (`ParamCollection::allocatedRampSteps()`). Without one, because the allocation failed, which isn't tried again,
  or because a collection gained automation some other way, the collection's curves advance without held ramps:
  each tick advances the curve instead, which plays the same values a little more slowly.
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

- Code that runs only on load, save, a clip's copy, undo/redo or a user edit runs from SDRAM, leaving internal RAM
  for the audio path.
- The linker script places serialization there, as it does GUI code: any function named `*ToFile` or `*FromFile`,
  or taking a `Serializer` or `Deserializer`. Other such code is marked `PLACE_SDRAM_TEXT`.
- `PLACE_SDRAM_TEXT` must never be used on code that can run while rendering, nor on code a playing song reaches
  through the sequencer or live input: running it from SDRAM costs cache misses where timing matters.
- Edit and undo code is marked so: the undo records and `ActionLogger::revert()`, automation copy and paste, the
  route keys of song files, Track Link's records, the sound template checks, and the arranger's deletion of time
  and undo of its insert. After review, so is the edit and setup code the layers added to or grew: binding a
  whole set to its baselines (`ParamSet::bindPresetValues()`), notes moving or nudging their automation, horizontal
  shifts, deleting and swapping routes, `setupPatching()`, `initParams()`, `ConsequenceParamChange`'s helpers and
  recording a tempo change for undo.
- Code a playing song can reach stays in internal RAM, with a comment above it saying why:
  - a clip launch, which can run in the audio routine, checking its clip is bound (`isBoundToPresetValues()`);
  - recording: `ActionLogger::getNewAction()` for each recorded note, `AutoParamData::setCurrentValueBasicForSetup()`
    from `InstrumentClip::recordNoteOn()`, and `Action::recordParamChangeDefinitely()` for recorded automation;
  - live input: `setValueForRegion()` for a held region, `deleteAutomation()` from `setValueForLiveInput()`,
    `AutoParamData::bindClipValue()` as MPE input creates expression parameters, and
    `MIDIParamVector::rebindAfterMove()` as a CC's first message creates its parameter;
  - an overdub's clone at a loop point: `ParamManager::cloneParamCollectionsFrom()`, every collection's
    `beenCloned()` and `LazyParamNodeVector::cloneFrom()`;
  - `trimToLength()`, `generateRepeats()` and `appendParam()`, which linear recording reaches.

## Performance compared with main

The whole series against `main`, both Release builds from the same toolchain and settings.

- Code size is this commit's code, measured against `main` at `10150db778`, the commit the series is based on. It
  includes the fixes to main's own code at the start of the series.
  Measure it again, with `task-elfsize.py` against the `main` it's based on, whenever the code or `main` changes.
- Heap, CPU, render headroom and voices were measured against `main` at `b6d9dafcdb`, before the series was moved onto
  a later `main`, and at an earlier head of the series, with the code of `8780f87f5c`. Most review fixes since then
  don't change the render path: the edit, undo and save code they changed runs outside rendering. Three do run while a
  song plays: where a collection's step array is allocated, what a node event reads, and how a patch cable set
  refreshes the strengths it resolved. Fixes after the second review change no code that renders: they change edits,
  live input as it arrives, saving, loading and the controls.
- Commit ids below are on the review branch (`Refactor-params-for-outputs-v4-review`), which keeps each review's
  fixes as commits of their own.
- A reviewer ran the CPU tables again, with separate builds, card images and harness. No run on any firmware had
  an underrun.
  - At `8780f87f5c`: as saved −2.8% to +1.9% in cycles a frame over the same 19 files, −0.3% on average, with
    2,449 → 2,452 culls; the 10 arrangements −5.3% to +1.4%; section launches on 13 songs −3.1% to +0.4%. Each
    song's change as saved was within 1.4 points of the table's, except Bnl Comm-Beta's, below.
  - With the first review's fixes (`960dda3eb9`): as saved −2.7% to +1.2% against `main` over the 18 songs, −0.5%
    on average, each within 0.6% of the head before the fixes; arrangements −4.4% to +1.1%; section launches −3.5%
    to +0.8%.
  - With the second review's fixes (`a75ef13612`), which change no code that renders: as saved −2.9% to +3.1%,
    −0.4% on average, with 2,452 culls. Each song is within 0.7% of the build before, except Glitchy_2 at +1.9%,
    a song whose two runs on one firmware differ by as much: 7,394 and 7,193 cycles a frame here, 7,169 and 7,319
    on `main`, 7,304 and 7,438 at `8780f87f5c`.

### Summary

Whether there's a performance problem is decided by average CPU load, worst-case render time, and underruns and voice
culls. The other metrics help find the cause of one.

| Measure | Change from `main` |
| --- | --- |
| Average CPU load (cycles a frame) | −5.2% to +3.4% over the 34 runs, −0.3% on average. The heaviest songs, above 7,000 cycles a frame, −1.4% to +1.1% |
| Worst-case render time (the costliest 100 ms) | −5.0% to +2.2%, −0.5% on average. The heaviest songs −0.2% to +0.2% |
| Underruns | None on either firmware |
| Voice culls | 2,575 on `main`, 2,584 on the branch, over every run. Per song they move with timing, e.g. Wake Up 2 172 → 180, SONG1I 9 → 2 |
| Code and static data in internal RAM | +38,336 bytes, so the internal heap is 38,336 bytes (2.25%) smaller |
| Code and static data in SDRAM | +74,588 bytes, and the SDRAM heap 77,112 bytes (0.12%) smaller |
| Internal heap a song uses | −35.0 to +14.0 KB over the 18 problem songs and the synth preset shared with them |
| SDRAM heap a song uses | +2.0 to +170.1 KB, mostly 1 KB of baselines per sound, kit row and audio output |

For troubleshooting:

- No near misses on either firmware. The fewest samples still queued ranged from 16 to 32 on `main` and 18 to 31 on the
  branch, lower on some songs (Bnl Comm-Beta 32 → 27) and higher on others ("2" 16 → 23).
- Peak voices differ by one to three either way as voice timing moves, e.g. Wake Up 2 20 → 23, Glitchy_2 the same.
- A single render's cost can swing more, e.g. Bnl Comm-Beta's 99th percentile +28.3% while moving between sections,
  with its costliest 100 ms −0.3%.

Conclusions:

- **CPU is at parity.** The layers' render cost was brought back to `main`'s over the series (see
  [History](#history-how-the-render-cost-was-brought-down)). Rendering reads one resolved value per parameter, as
  `main` read one value.
- **Memory is the cost.** Internal RAM pays for the audio path's wider values; SDRAM for the baselines, file formats,
  Track Link and Reset, which only run on load, save or an edit.

### How it was measured

| Measure | Tool | Detail |
| --- | --- | --- |
| Code and static data | `scripts/tasks/task-elfsize.py`, the PR's size check | The ELF's sections, split by address into internal RAM (`0x20…`) and SDRAM (`0x0C…`) |
| What the code is | `arm-none-eabi-nm` on both ELFs | Each symbol's size and address, grouped by class or source file |
| Object sizes | A probe compiled with each revision's flags | `sizeof` of the parameter objects on ARM |
| Heap, CPU, render headroom, voices | delugemu with its cache model (`libdzcache`) | The problem songs in `build/perf/problem_songs`, each played on both firmwares |

Each song was loaded from an SD card image, played for 5 s, then measured over a 30 s window of guest time:

- **As saved:** Play in the view the song was saved in, so the clips it saved playing.
- **Arrangement:** for the 10 songs with one, Play from the arranger.
- **Sections:** for the 5 songs with several sections and no arrangement, moving between their 4 busiest sections
  every 8 s: launched at once (Shift and its section pad) in the grid layout, or armed for the loop's end (its section
  pad) in the rows layout.

The cache model counts each render's instructions, L1 instruction and data misses and device accesses, and drives the
guest's clock from them, so the codec drains as fast as a heavier render lets it.

| Metric | Source |
| --- | --- |
| Cycles per frame | The window's estimated cycles (1.3 × instructions + 9 × L1 instruction misses + 25.6 × L1 data misses + 60 × device accesses) over its frames |
| p99 render, worst 100 ms | The 99th percentile of each render's cycles per frame, and the costliest 4,410 frames |
| Render headroom | `AudioEngine::renderHeadroom` over the window: the fewest samples still queued when a render started, renders starting with fewer than 16 queued (near misses), and times the codec ran out (underruns) |
| Voices | Every sound's voice count every 100 ms of guest time. Audio clips' voices aren't counted |
| Voice culls | Calls to `AudioEngine::forceReleaseOneVoice()` over the whole run |
| Heap | A walk of every allocator region after loading, and at 15 points while playing |

### Code size

#### Sections

| Memory | Section | `main` | Branch | Change |
| --- | --- | ---: | ---: | ---: |
| Internal RAM | text | 667,108 | 703,684 | +36,576 |
| | rodata | 334,500 | 336,068 | +1,568 |
| | data | 10,528 | 10,528 | 0 |
| | bss | 216,744 | 216,936 | +192 |
| | **total** | 1,228,880 | 1,267,216 | **+38,336** |
| SDRAM | text | 732,044 | 804,120 | +72,076 |
| | rodata | 146,900 | 148,988 | +2,088 |
| | data | 49,452 | 49,500 | +48 |
| | bss | 165,660 | 166,036 | +376 |
| | **total** | 1,094,056 | 1,168,644 | **+74,588** |
| Heap | internal | 1,707,212 | 1,668,876 | −38,336 (−2.25%) |
| | external | 65,960,580 | 65,883,468 | −77,112 (−0.12%) |

#### Reading the PR's size table

The PR's check prints the same table. Each row:

| Row | Holds |
| --- | --- |
| text | Code. Internal RAM holds the audio path and anything it calls; SDRAM, through the linker script and `PLACE_SDRAM_TEXT`, code which only runs on load, save, clone, undo or an edit |
| rodata | Constants: lookup tables, strings, vtables |
| data | Initialised globals, copied from the image |
| bss | Zero-initialised globals |
| total | The static image in that memory |
| Heap | What's left for the allocator. The internal heap runs from the end of the internal image to the program stack; the external heap from the end of the SDRAM image to the end of SDRAM |

- **Code is memory.** The firmware runs from RAM: the whole image is copied into internal RAM and SDRAM at boot. Every
  byte the image grows comes out of the heap in the same memory.
- **Internal:** the image grows 38,336 bytes and the heap shrinks as much.
- **External:** the image grows 74,588 bytes and the heap shrinks 77,112. The C++ unwind tables (`.exceptions`, in
  SDRAM), which the table doesn't list, grow 2,536 bytes, and alignment gives back 12.
- **What else moves SDRAM rodata.** The image holds its version string, which ends in `-dirty` when the tree has
  uncommitted changes, and one source file's path, from a log call in `time_stretcher.cpp`. So two builds of one
  commit differ by 8 bytes with the first, and by up to a few tens with the length of the folder they were built
  in. Both columns here are builds of committed trees, in folders whose paths are the same length.
- **And internal text.** The branch column is a build of this commit's code, at a commit id it had before the
  documents last changed. A commit with the same sources and another id built 16 bytes more internal code, with
  functions at other addresses: the build's layout depends on the commit's id, which is in the version string. So a
  later commit which changes no code can still move this table by a few bytes.
- **Earlier heads.** The PR's size check on an early head of the series showed internal +46,630 and external +51,904.
  Moving edit and undo code to SDRAM since then (see [Recovered memory](#recovered-memory)) traded about 10 KB of
  internal RAM for SDRAM.

#### What the code is

Each symbol's size in both ELFs, grouped by what it belongs to. Totals are the symbols' sizes, which leave out
padding between them.

The table is this commit's code, against the same `main` as the sections above. Code the review fixes added:

- Under "Automation curves and playback", in internal RAM: playback's node events writing a curve's value without
  reading its baseline, node storage reserved in one allocation while a file is read, and a clone allocating the ramp
  steps its automation needs.
- "Parameter collections and patching" keeps about 800 internal bytes fewer than before the reviews, as the arranger's
  deletion of time now runs from SDRAM, inlined into the arranger view, as does undoing an insert of time.
- "Other" holds MIDI CC dispatch split so input arriving while a song is written can wait
  (`PlaybackHandler::offerReceivedCCToParams`), which LTO inlines more into from its own file. It runs as a message
  arrives, not in render. So does MIDI Follow's filter of the echoes of its own feedback, under "Controls, menus and
  views", 602 internal bytes with its lookup of an arrangement take's parameter.
- In SDRAM: the cut's rule, the controls' lookups which create nothing and the value they show, the polarity linked
  edits give the routes they create, giving back node storage a file didn't need, MIDI input held while a song is
  written and replayed after (`Output::SongWrite`, about 1.5 KB, less than the queue of held edits it replaced), and
  a template reserving the patching of every clip it rebuilds (`deluge::soundTemplateFits()`, 1.4 KB).

| Part of the change | Internal RAM | SDRAM | Where it grew |
| --- | ---: | ---: | --- |
| Automation curves and playback | +14,352 | +6,938 | The tick and interpolation paths' full-width offsets and held ramps (`tickSamplesGeneral`, `tickTicks`, `processCurrentPos`, `setupInterpolation`); live input (`setValueForLiveInput`). Curve edits (`paste`, `copy`) run from SDRAM |
| Parameter collections and patching | +12,565 | +2,214 | Clip values and resolved render values in the collections' tick loops; reserved patching rebuilds (`PatchCableSet::setupPatching`); MIDI CC creation. Deleting arranger time runs from SDRAM |
| Sounds, clips and songs | +6,527 | +3,116 | Render reads through `ParamRenderValues`; whole-value copies into arrangement repeats (`AudioClip::posReachedEnd`); automation mode. In SDRAM, the sound templates' checks and MIDI input held while a song is written |
| Preset baselines and file formats | +1,648 | +28,254 | Baseline tables and binding; the layered strings and the baseline tables' readers and writers; preset saves |
| Undo records | −1,028 | +7,602 | Clip value records, snapshots and `ActionLogger::revert()`, now in SDRAM, so less internal code than `main` |
| Track Link | +298 | +14,760 | Linked edits, their undo records and reservations |
| Reset Param Values | +316 | +4,766 | The reset, its records and its menu |
| Controls, menus and views | +570 | +5,768 | Menus and views reading and writing the layer a control edits, and showing the value it edits; the arranger's deletion of time, inlined into its encoder. In internal RAM, MIDI Follow's echo filter and take lookup. In SDRAM too, the menu items' vtables, each one entry longer for an item to say it refused an edit, a fix to main's code |
| Other | +3,161 | +776 | Switch tables and static initialisers; MIDI CC dispatch to parameters, which LTO inlines more of from its own file |
| **Total** | **+38,409** | **+74,194** | |

### Memory

#### Parameter objects

Sizes on ARM. The allocator hands out power-of-two blocks with an 8-byte header, so an object's block is the next
power of two above its size plus 8.

| Object | `main` | Branch | Block, `main` → branch | How many |
| --- | ---: | ---: | --- | --- |
| `AutoParam` | 20 | 8 | Inside its collection | One per parameter |
| `ClipParamValue` | – | 12 | Inside its collection | One per fixed parameter, route and CC |
| Resolved render value | – | 4 | Inside its collection | One per fixed parameter and cable slot |
| `ParamNodeVector`, a curve's header | 56 | 104 | 64 → 128 B, internal | One per automated parameter |
| `ParamNode` | 12 | 12 | In its curve's array | One per node |
| `UnpatchedParamSet` alone, with its resolved values | 888 | 920 + 172 | 1 KB → 1 KB + 256 B, internal | One per audio clip, kit clip and song |
| A sound's three collections, allocated together | 3,068 | 3,676 | 4 → 4 KB, internal | One per synth clip and kit row |
| `ExpressionParamSet` | 84 | 120 | 128 → 128 B | One per clip or row with expression |
| `MIDIParamCollection` | 68 | 92 | 128 → 128 B | One per MIDI clip |
| An output's baselines (`ModControllableAudio::PresetValues`) | – | 680 | – → 1 KB, SDRAM | One per synth, kit, sound drum and audio output, when first needed |
| A MIDI instrument's CC baselines | – | 496 | – → 512 B, SDRAM | One per MIDI instrument, when first needed |
| `Song` | 2,392 | 2,232 | | One |
| `SoundInstrument`, `SoundDrum`, `Kit`, `AudioOutput` | | +8 to +12 each | | |
| `MIDIInstrument` | 708 | 724 | | |
| `InstrumentClip`, `AudioClip`, `NoteRow` | | unchanged | | |

What a song pays for, compared with `main`:

| Song content | Internal RAM | SDRAM |
| --- | --- | --- |
| A synth clip or kit row | None: its collections fill the same 4 KB block | 1 KB for its output's or drum's baselines, once per output or drum |
| An audio clip, or a kit clip's own parameters | 256 B for its resolved values | 1 KB per audio output |
| An automated parameter | 64 B for its curve's header | – |
| A collection with automation | 256 B for its step array, for each of the fixed parameters and the cable set which has any | – |
| A MIDI instrument | – | 512 B for its CC baselines |

#### Heap while playing

Heap the problem songs used, from the allocator's internal and SDRAM regions (not the sample cache), after loading
and at its most while playing as saved, `main` → branch.

| Song | Internal, loaded | Internal, most while playing | SDRAM, loaded | SDRAM, most while playing |
| --- | --- | --- | --- | --- |
| Bnl Comm-Beta 64Bar Voice Drop | 780.1 → 790.0 KB (+9.9) | 780.5 → 790.4 KB (+9.9) | 202.3 → 231.1 KB (+28.8) | 202.3 → 231.1 KB (+28.8) |
| Example2 | 1,486.4 → 1,491.6 KB (+5.1) | 1,486.5 → 1,491.6 KB (+5.1) | 176.7 → 255.2 KB (+78.4) | 176.7 → 255.2 KB (+78.4) |
| 2 | 1,248.9 → 1,252.0 KB (+3.1) | 1,250.8 → 1,253.9 KB (+3.1) | 174.8 → 234.4 KB (+59.6) | 412.8 → 472.4 KB (+59.6) |
| Cordae | 462.1 → 464.6 KB (+2.5) | 468.1 → 470.2 KB (+2.1) | 171.5 → 199.4 KB (+27.8) | 239.8 → 267.6 KB (+27.8) |
| Ms Noise Bug 4 | 274.5 → 274.7 KB (+0.2) | 277.9 → 278.2 KB (+0.2) | 184.2 → 186.3 KB (+2.0) | 189.2 → 191.2 KB (+2.0) |
| 24 May 17 Jam 2 | 372.3 → 374.4 KB (+2.2) | 374.3 → 376.5 KB (+2.2) | 171.2 → 189.6 KB (+18.4) | 322.2 → 340.6 KB (+18.4) |
| Glitchy_2 | 553.5 → 554.5 KB (+1.0) | 556.4 → 557.3 KB (+1.0) | 171.6 → 195.5 KB (+23.9) | 244.8 → 268.7 KB (+23.9) |
| CLickybasswobble | 161.6 → 161.8 KB (+0.2) | 161.6 → 161.8 KB (+0.2) | 168.1 → 170.1 KB (+2.0) | 168.1 → 170.1 KB (+2.0) |
| I'Ll Make You A Deal 2 | 532.2 → 537.0 KB (+4.8) | 534.8 → 539.8 KB (+5.0) | 172.6 → 198.5 KB (+25.9) | 790.8 → 814.6 KB (+23.9) |
| Grunnmur 58 Nobass 14 Comm-Test | 747.1 → 761.0 KB (+13.8) | 748.7 → 762.7 KB (+14.0) | 211.6 → 258.3 KB (+46.7) | 387.8 → 434.5 KB (+46.7) |
| Reel9 2 | 531.9 → 534.0 KB (+2.1) | 532.8 → 534.9 KB (+2.1) | 170.2 → 184.2 KB (+13.9) | 288.2 → 300.2 KB (+11.9) |
| Ac 2 | 578.7 → 581.4 KB (+2.7) | 579.1 → 581.8 KB (+2.7) | 172.4 → 206.7 KB (+34.3) | 862.5 → 896.7 KB (+34.3) |
| SONG1I | 1,728.1 → 1,693.2 KB (-35.0) | 1,729.0 → 1,694.0 KB (-35.0) | 928.0 → 1,096.6 KB (+168.7) | 1,980.1 → 2,150.2 KB (+170.1) |
| Wake Up 2 | 850.9 → 852.5 KB (+1.6) | 853.6 → 855.2 KB (+1.6) | 172.6 → 213.4 KB (+40.7) | 1,346.6 → 1,429.4 KB (+82.7) |
| 06 Ilove Techno Song_Final_2 | 1,518.6 → 1,526.9 KB (+8.3) | 1,519.8 → 1,528.3 KB (+8.5) | 176.1 → 203.9 KB (+27.8) | 436.2 → 464.0 KB (+27.8) |
| Melopartage-2 2 | 799.5 → 806.1 KB (+6.6) | 800.3 → 807.1 KB (+6.9) | 181.2 → 200.1 KB (+18.9) | 567.2 → 588.1 KB (+20.9) |
| Stacattoriffic 3 | 1,685.8 → 1,651.1 KB (-34.6) | 1,687.5 → 1,652.9 KB (-34.6) | 356.3 → 444.6 KB (+88.3) | 528.5 → 616.7 KB (+88.3) |
| 001 Test | 164.5 → 164.8 KB (+0.2) | 205.7 → 206.0 KB (+0.2) | 168.4 → 170.4 KB (+2.0) | 168.4 → 170.4 KB (+2.0) |
| 002 Test Mods | 164.6 → 164.9 KB (+0.2) | 181.8 → 178.1 KB (-3.8) | 168.3 → 170.4 KB (+2.0) | 168.3 → 170.4 KB (+2.0) |

- Songs with many kit rows use less internal heap than on `main`, e.g. SONG1I −35.0 KB: the smaller `AutoParam` and
  curve-free parameters outweigh the rest.
- SDRAM grows with the number of sounds and outputs, each keeping 1 KB of baselines: SONG1I has 467 sounds.
- A reviewer's walk of the allocator's regions, on separate builds, gave each song's change within 1.8 KB of this
  table's: internal −36.0 to +13.8 KB after loading, SDRAM +2.1 to +170.3 KB.
- The table is from before a collection's step array was allocated with its automation (see
  [Resolved render values](#resolved-render-values)). That takes up to 7.8 KB more internal heap after loading
  (Melopartage-2 2, most of whose automated clips aren't playing) and 1 KB or less on 17 of the 19 files. Where the
  internal heap is full, as on SONG1I and Stacattoriffic 3, the arrays go to SDRAM: 5.5 and 2.0 KB.
- The table's songs are in the old format, whose reader reserves a curve's nodes at once. The layered format's
  reader now does too, where it grew each curve node by node. On those same two songs saved in the layered format,
  that leaves 12 and 38 KB more of the internal heap free after loading, with 17 and 42 KB more in SDRAM: a curve's
  nodes in one block go to SDRAM where the internal heap has no block that size left.

#### Recovered memory

| Change | Saves | Where |
| --- | --- | --- |
| Edit, undo and file code marked `PLACE_SDRAM_TEXT` (see [Code placement](#code-placement)) | About 10 KB of internal code, moved to SDRAM | The static image |
| The edit and setup code the layers added or grew, marked `PLACE_SDRAM_TEXT` after review (see [Code placement](#code-placement)) | About 11 KB of internal code, 27 functions, moved to SDRAM | The static image |
| Deleting arranger time (`ParamSet::deleteTime()`) and undoing an insert of it (`ConsequenceArrangerParamsTimeInserted::revert()`) marked `PLACE_SDRAM_TEXT` | 530 bytes of internal code on `main`, and more with this series' versions, moved to SDRAM. Only the arranger's delete and the undo call them | The static image |
| A standalone unpatched set's resolved values in a block of their own | 768 B of internal heap per audio clip, kit clip and song: 1 KB + 256 B rather than 2 KB. 29.4 KB on the audio-heavy Bnl song | The heap |

Investigated, not changed:

- **An output's baselines in a 512-byte block.** A sound's baselines need at least 596 bytes, and two 512-byte
  blocks take as much as one 1 KB block. Only kits and audio outputs, which have no patched parameters, could
  shrink, which would save about 0.1% of SDRAM.

### CPU

#### The problem songs

Render cost on both firmwares over the 30 s window, `main` → branch. A change of a percent or two is within what a
different interleaving of the same work gives.

##### As saved

| Song | Cycles per frame | Change | p99 render | Worst 100 ms | Fewest queued | Near misses | Underruns | Voices, average / most | Culls |
| --- | ---: | ---: | ---: | ---: | --- | --- | --- | --- | --- |
| Bnl Comm-Beta 64Bar Voice Drop | 2,614 → 2,703 | +3.4% | +4.3% | +2.0% | 32 → 27 | 0 → 0 | 0 → 0 | 0 / 4 → 0 / 3 | 0 → 0 |
| Example2 | 2,641 → 2,623 | -0.7% | -1.3% | -0.7% | 16 → 18 | 0 → 0 | 0 → 0 | 1 / 2 → 1 / 1 | 0 → 0 |
| 2 | 7,764 → 7,763 | -0.0% | -0.6% | -0.0% | 16 → 23 | 0 → 0 | 0 → 0 | 13 / 17 → 13 / 16 | 0 → 0 |
| Cordae | 5,021 → 4,928 | -1.9% | +0.1% | -1.9% | 32 → 31 | 0 → 0 | 0 → 0 | 5 / 11 → 5 / 10 | 0 → 0 |
| Ms Noise Bug 4 | 3,115 → 3,141 | +0.8% | +1.6% | +0.4% | 30 → 31 | 0 → 0 | 0 → 0 | 8 / 17 → 8 / 18 | 0 → 0 |
| 24 May 17 Jam 2 | 6,256 → 6,229 | -0.4% | -0.2% | -0.7% | 27 → 27 | 0 → 0 | 0 → 0 | 9 / 13 → 9 / 14 | 0 → 0 |
| Glitchy_2 | 7,369 → 7,448 | +1.1% | +0.1% | -0.0% | 27 → 31 | 0 → 0 | 0 → 0 | 7 / 12 → 7 / 12 | 84 → 86 |
| CLickybasswobble | 827 → 846 | +2.3% | +2.0% | +2.2% | 27 → 27 | 0 → 0 | 0 → 0 | 0 / 0 → 0 / 0 | 0 → 0 |
| I'Ll Make You A Deal 2 | 7,869 → 7,850 | -0.2% | +0.4% | -0.1% | 27 → 31 | 0 → 0 | 0 → 0 | 10 / 14 → 10 / 15 | 9 → 7 |
| Grunnmur 58 Nobass 14 Comm-Test | 5,916 → 5,896 | -0.3% | +1.2% | -0.3% | 32 → 27 | 0 → 0 | 0 → 0 | 7 / 9 → 7 / 9 | 0 → 0 |
| Reel9 2 | 4,292 → 4,294 | +0.0% | +0.2% | -0.2% | 27 → 31 | 0 → 0 | 0 → 0 | 3 / 8 → 3 / 8 | 0 → 0 |
| Ac 2 | 4,216 → 4,120 | -2.3% | -3.4% | -1.6% | 27 → 27 | 0 → 0 | 0 → 0 | 0 / 1 → 0 / 1 | 0 → 0 |
| SONG1I | 8,076 → 7,965 | -1.4% | -0.2% | -0.2% | 27 → 27 | 0 → 0 | 0 → 0 | 9 / 16 → 10 / 17 | 9 → 2 |
| Wake Up 2 | 8,107 → 8,111 | +0.0% | +0.2% | -0.2% | 27 → 31 | 0 → 0 | 0 → 0 | 16 / 20 → 16 / 23 | 172 → 180 |
| 06 Ilove Techno Song_Final_2 | 3,661 → 3,646 | -0.4% | +0.3% | -0.5% | 27 → 27 | 0 → 0 | 0 → 0 | 2 / 4 → 2 / 4 | 0 → 0 |
| Melopartage-2 2 | 7,861 → 7,877 | +0.2% | +0.5% | +0.2% | 30 → 27 | 0 → 0 | 0 → 0 | 9 / 10 → 9 / 10 | 0 → 0 |
| Stacattoriffic 3 | 5,368 → 5,323 | -0.8% | +6.3% | -1.6% | 30 → 27 | 0 → 0 | 0 → 0 | 9 / 11 → 9 / 11 | 0 → 0 |
| 001 Test | 8,269 → 8,275 | +0.1% | +0.3% | +0.2% | 30 → 27 | 0 → 0 | 0 → 0 | 56 / 58 → 56 / 58 | 1095 → 1094 |
| 002 Test Mods | 8,271 → 8,277 | +0.1% | +1.2% | +0.0% | 30 → 27 | 0 → 0 | 0 → 0 | 50 / 52 → 50 / 51 | 1107 → 1106 |

##### Arrangement

| Song | Cycles per frame | Change | p99 render | Worst 100 ms | Fewest queued | Near misses | Underruns | Voices, average / most | Culls |
| --- | ---: | ---: | ---: | ---: | --- | --- | --- | --- | --- |
| Cordae | 5,028 → 4,932 | -1.9% | +0.6% | -1.7% | 30 → 28 | 0 → 0 | 0 → 0 | 5 / 9 → 5 / 9 | 0 → 0 |
| 24 May 17 Jam 2 | 2,192 → 2,153 | -1.8% | -5.9% | -0.3% | 31 → 31 | 0 → 0 | 0 → 0 | 1 / 5 → 1 / 5 | 0 → 0 |
| Grunnmur 58 Nobass 14 Comm-Test | 5,914 → 5,897 | -0.3% | +0.6% | -0.3% | 30 → 31 | 0 → 0 | 0 → 0 | 7 / 9 → 7 / 9 | 0 → 0 |
| Reel9 2 | 4,292 → 4,296 | +0.1% | +0.1% | -0.3% | 30 → 31 | 0 → 0 | 0 → 0 | 3 / 8 → 3 / 8 | 0 → 0 |
| Ac 2 | 4,217 → 4,120 | -2.3% | -3.4% | -1.7% | 30 → 31 | 0 → 0 | 0 → 0 | 0 / 1 → 0 / 1 | 0 → 0 |
| SONG1I | 5,114 → 4,845 | -5.2% | -9.6% | -3.1% | 30 → 27 | 0 → 0 | 0 → 0 | 1 / 5 → 1 / 5 | 0 → 0 |
| Wake Up 2 | 3,989 → 4,007 | +0.5% | +0.9% | -0.3% | 30 → 31 | 0 → 0 | 0 → 0 | 4 / 8 → 4 / 8 | 0 → 0 |
| 06 Ilove Techno Song_Final_2 | 3,662 → 3,648 | -0.4% | +0.9% | -0.6% | 30 → 31 | 0 → 0 | 0 → 0 | 2 / 4 → 2 / 4 | 0 → 0 |
| Melopartage-2 2 | 7,861 → 7,878 | +0.2% | -0.2% | +0.1% | 27 → 31 | 0 → 0 | 0 → 0 | 9 / 10 → 9 / 10 | 0 → 0 |
| Stacattoriffic 3 | 5,397 → 5,322 | -1.4% | +4.0% | -5.0% | 30 → 27 | 0 → 0 | 0 → 0 | 9 / 13 → 9 / 11 | 0 → 0 |

##### Sections

| Song | Cycles per frame | Change | p99 render | Worst 100 ms | Fewest queued | Near misses | Underruns | Voices, average / most | Culls |
| --- | ---: | ---: | ---: | ---: | --- | --- | --- | --- | --- |
| Bnl Comm-Beta 64Bar Voice Drop | 2,986 → 3,071 | +2.8% | +28.3% | -0.3% | 32 → 27 | 0 → 0 | 0 → 0 | 0 / 4 → 0 / 4 | 0 → 0 |
| Example2 | 6,582 → 6,538 | -0.7% | -0.3% | +0.4% | 16 → 20 | 0 → 0 | 0 → 0 | 9 / 15 → 9 / 15 | 1 → 0 |
| 2 | 6,989 → 7,026 | +0.5% | -0.1% | +0.0% | 17 → 18 | 0 → 0 | 0 → 0 | 10 / 16 → 11 / 17 | 1 → 1 |
| Glitchy_2 | 7,160 → 7,239 | +1.1% | +0.7% | +0.0% | 27 → 27 | 0 → 0 | 0 → 0 | 7 / 14 → 6 / 14 | 95 → 106 |
| I'Ll Make You A Deal 2 | 5,927 → 5,869 | -1.0% | -0.2% | +0.1% | 30 → 27 | 0 → 0 | 0 → 0 | 5 / 14 → 5 / 14 | 2 → 2 |

- **No underruns, and culls move only with timing.** Wake Up 2 172 → 180, against 1,095 → 1,094 for 001 Test.
- **The heaviest songs are at parity:** 001 Test and 002 Test Mods +0.1%, Wake Up 2 0.0%, SONG1I −1.4%.
- **Bnl Comm-Beta is +3.4%**, the most of any song. It's one of the lightest songs, 2,703 cycles a frame, with 22 audio
  clips. The extra cost is about 3.5 L1 data misses a frame on the outputs and clips `Song::renderAudio()` visits each
  render, which collide in the cache because the heap is laid out differently, not on the parameters' resolved values
  (see [Resolved values in a block of their own](#resolved-values-in-a-block-of-their-own)). A second build of the
  same two commits, run by a reviewer with a separate harness and a later delugemu, gave 2,701 → 2,701, so the
  difference doesn't follow the code from one build to the next.
- **CLickybasswobble is a synth preset, not a song.** Loaded as a song it gives an empty one with a default synth, so
  its rows are the cost of rendering nothing.

#### History: how the render cost was brought down

Earlier stages of the series, measured on synthetic stress songs built for this work, with the same cache model:
Heavy and Mixed automate many parameters of many clips, Cables many routes, FxOn the song's effects, and KitMid a
kit's rows. Each row is cycles per frame against the `main` of the time. The current figures are those above.

| Stage | Heavy | Mixed | Others | What changed |
| --- | ---: | ---: | --- | --- |
| Layers as first written | +17.8% | +17.8% | | Real-time keep-up fell from 0.928 to 0.80 |
| Single-pass tick, packed nodes, cold code in SDRAM | +14.3% | | | `ParamNode` back to 12 bytes; one pass per automation tick; the patcher and arpeggiator share one value reader |
| Baseline version cache, 32-bit ramp fast path | +10.6% | +10.7% | FxOn +6.8%, Cables +4.4%, KitMid +4.2% | A curve reuses its value until a baseline changes |
| Inlined render reads | +0.9% | | | The render reader's version check hoisted out of loops |
| Resolved render values, held ramps, baselines in SDRAM | +1.0% | +1.4% | FxOn +0.7%, Cables +1.3%, KitMid 0.0%, plain songs −0.2 to −0.4%, dense cable songs −5.5 to −13.9% | Rendering reads one resolved value; a collection advances its ramps in an array |
| A control edit invalidates one parameter | +1.0% while turning a knob, from +5.0% | | FxOn +1.7% from +2.6%, KitMid +1.9% from +3.2% | Turning a knob once every 3 ms of guest time |

What the instruction counts showed along the way:

- **The calls were the same; each cost more.** Heavy made the same calls as `main`: about 558 automation ticks and
  572 notifications per 128-frame render, and about 520 parameter reads.
- **The tick doubled.** `tickSamples` took about 84 instructions a call against `main`'s 42: a 64-bit increment, a
  clamp of about 18 instructions and a 64-bit multiply of about 12. A 32-bit path for a ramp that stays in range,
  now the collection's held ramp, brought it back.
- **Curves missed the cache.** About 300 cycles a frame were cache misses on curve headers scattered across the heap.
  The collection now holds each held ramp's step and every parameter's resolved value in arrays it reads in order.
- **Every read resolved the layers.** A render read added the baseline, clip offset and curve. Resolved values,
  refreshed only when a version says a value may have changed, made it one load. A verification build compares every
  resolved read with the layers: no mismatches in any song.
- **Edit code moved out of the cache's way.** Moving edit and undo code to SDRAM lowered L1 instruction misses by 1 to
  5 a frame on most problem songs.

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
  recreates missing baseline routes when there's capacity, with the baseline's polarity. Automated routes keep their
  curves, even with a zero clip value.
- Expression parameters have no baseline and are excluded.
- With Track Link, it still resets the current clip's offsets to the current shared baseline.

### When it's refused

A reset is refused before any value changes:

- when it couldn't be undone, for lack of memory or while recording the arrangement;
- without memory for the baselines it resets to;
- without memory to rebuild the clip's patching, when it deletes or recreates a route. It reserves that before
  changing anything, so a route it deletes can't stay in its slot, playing nothing;
- when its baselines may hold edits: they were taken after an earlier bind failed for memory, e.g. setting up a new
  song or loading a MIDI clip. Until a preset save sets them all again, Reset refuses them. A clone of the output,
  e.g. one an audio overdub creates, takes whether its baselines may be late, and marks them late when it can't
  hold them.

### Undo

- A reset is one undoable action. Every value it changes is recorded first, as its clip value alone
  (`ConsequenceClipValueChange`): a reset leaves curves as they are, so its record copies none of their nodes.
- The song's tempo automation is absolute, so a reset of its clip value rebases the nodes to keep the tempos they play.
  Undo and redo give back the clip value the same way.
- Undo deletes a route or CC the reset recreated, failing without memory to rebuild the patching rather than
  leaving it. Redo recreates it, giving a route the polarity the reset did.
- Undo restores the polarity a deleted route had, even if the default polarity has changed since: the value record
  keeps it, in padding which costs nothing.
- Only a route the reset deleted at zero strength has a record of its own (`ConsequenceResetEntry`), which gives it
  back with its polarity. Restoring its value alone would delete it again, as a route without automation, offset or
  baseline.
- A reset which fails partway, e.g. without memory to recreate a route, keeps its action with only what it changed.
  Undo and redo leave alone a route or CC it didn't create.
- A reset which fails before changing anything, e.g. without a slot for the only route it recreates, keeps no
  action and leaves the redo history, as one with nothing to change does. Only a reset which changed something
  replaces the redo history (`ParamManager::resetValuesAsAction()`).
- Undoing a song reset which changed the tempo also restores the tempo clock. One which left the tempo alone doesn't
  touch the clock, as tempo automation may have moved it since.
- The clock, and the tempo it caches from the automation, are restored once the rest of the action, including the
  tempo's value and curve, has reverted (`Consequence::actionReverted()`), in either direction.

## Track Link

### Overview

For users, see [Track Link](../menus/track_link.md).

Sound Actions includes a per-output **Track Link** toggle, on by default. While it's on, normal parameter controls
display and edit the output's baseline. Every clip using the output keeps its own offsets and relative curves, so
its values move with the shared baseline.

- It covers MIDI CCs, patch strengths, audio and kit global parameters, and the corresponding sound drum across kit
  clips. Song and expression parameters are unaffected.
- Live automation recording and explicit automation-region editing stay clip-local.
- Turning the toggle on or off doesn't change any parameter values.
- A new output starts with it on (`Output::kTrackLinkByDefault`). A song saved before the toggle existed writes no
  `trackLink`, so its outputs load with it on too; a song saved since loads with what it saved.
- The toggle and the edited baselines are saved with the output in the song. Like the track's other settings, the
  toggle is kept when the track's instrument or output is replaced.
- Toggling it sends MIDI Follow feedback for the layer the next CC will edit.

### Linked edits

- A linked edit updates the active clip, even when made from a different clip.
- It creates a missing MIDI CC or patch route in the other clips and in the owner's backed-up managers. A created
  parameter inherits the baseline with a zero offset.
- A route the edit creates takes the polarity of the edited clip's route. Where the edited clip lacks it too, a
  route the patch cable menu creates takes the polarity the menu shows (`Output::CreatedRoutePolarity`), and any
  other takes its baseline's, as a reset recreating it would. Routes clips already have keep theirs.
- The baseline keeps the polarity the edit gave the routes it created, so Reset recreates the route with it.
- A clip a bind failed for, e.g. on load, binds before the edit reads the baseline it replaces, capturing that
  baseline from the clips' values, so undo restores it rather than zero.
- Every clip binds again once the parameter has a baseline slot, so a route a clip created on its own, bound to a
  zero baseline until then, moves with the edit.
- Setting an unchanged shared value still creates the route or CC in clips which lack it.
- A sound template, gold knob, learned MIDI knob or the automation editor's encoder leaves a route the edited clip
  lacks to the linked edit, which creates it in every clip once all of them have room. So does a MIDI clip's gold
  knob a CC it lacks. A route or CC created ahead of a linked edit refused for memory would stay in that clip only
  (see [Only an edit creates a parameter](#only-an-edit-creates-a-parameter)).
- A route a clip creates on its own, e.g. for an automation lane, follows the shared strength.
- A learned MIDI knob sent its current position recalls a route's full shared strength in every clip lacking it,
  whichever clip receives it. The routes it recreates take the polarity of the receiving clip's route.
- Without Track Link, a control of a patch route a clip doesn't have reads zero, as the route plays nothing there,
  and editing it creates the route from zero.

### Capacity and memory

- Patch-route capacity and allocation failures are reported before the shared value changes.
- A linked MIDI CC edit makes room for the CC in every clip before creating it in any.
- Creating a route without memory to rebuild a clip's patching keeps the patching the clip had, and fails the edit.
- Deleting a cable without memory to rebuild the patching keeps it, playing nothing if it has no effect.
- A `PatchingReservation` allocates, before anything changes, the destination tables of every patch cable set a
  linked edit, a recall, an undo or a preset save will add routes to or delete routes from, so no rebuild can fail
  midway. A reserved set rebuilds into the same full-size tables, which are shortened to fit when the reservation
  ends.

### Sound templates

- A template reserves its cables' patching before changing anything, so its deletions can't fail. A template which
  changes none of the edited clip's cables, e.g. MPE on a sound without the cables it drops, or ADSR on one with its
  expression cables, only sets values, so reserves nothing (`deluge::soundTemplateFits()`).
- With Track Link, it checks that the routes it adds fit, together, in every clip sharing the sound, and in the
  sound's table of shared strengths. Without Track Link, it checks the edited clip has room for them.
- The check first binds every clip to the shared strengths. Baselines a bind left uncaptured, after it failed for
  memory, fill the table with the clip's routes, so they are counted before the template deletes any.
- It binds them even for a template adding no routes, e.g. MPE. Its parameter edits would otherwise bind them, and
  could fail for memory after the template had changed its envelope modes.
- With Affect Entire, every drum of the kit with a row in the clip is checked before any changes.
- A template refused for a cable slot, in a clip or the table of shared strengths, shows Too many patch cables, as
  main does for the edited clip; one refused for memory shows Insufficient RAM (`Sound::templateFits()`).
- The DX7 and sample templates change the sound's oscillators and filters, so every clip sharing the sound rebuilds its
  patching (`setupPatchingForAllParamManagers()`), with Track Link on or off. They reserve every such clip's patching
  first, and are refused without the memory, rather than applying and leaving a clip without its modulation. While
  they run, each reserved set holds full-size tables, 792 bytes of internal RAM, e.g. about 40 KB for a sound with 50
  clips, given back as the reservation ends.

### Clearing a route

- Setting a route's shared value to zero needs no capacity: clips without the route already follow a zero
  baseline. Clearing a route without a baseline slot needs no slot.
- It deletes the route from each clip it leaves without effect, reserving memory to rebuild their patching first,
  so it deletes the route from all of them or, without the memory, changes nothing.
- A zero baseline deletes routes left without effect from the owner's backed-up managers too, as they aren't
  notified like live clips.
- Zero-strength routes with a local offset are kept through saving and loading, since later shared edits can make
  them audible again.
- Reusing a zero baseline slot detaches only the routes bound to that slot.

### Undo and redo of linked edits

- Linked edits have a shared-baseline undo record, independent of automation-node snapshots. Linked sound-menu
  edits take part in undo, and during normal recording, linked edits share the recording transaction.
- Each linked edit's record notes, before its first edit, which clips and backups have the route, and its polarity
  there. Undo and redo restore exactly that:
  - they recreate the route only where it was;
  - they give it its polarity wherever it was;
  - they delete a route the edit added, unless something has given it an offset or automation since.
- Undoing or redoing an action first deletes the routes each of its edits added, so a route it restores can use a
  slot another edit frees. Then its edits returning a route to zero revert, freeing their baseline slots.
- A route whose baseline slot later edits reused reclaims a zero slot first, which routes that kept a local offset
  follow again.
- A linked edit creating a route gives its baseline the polarity the edit chose, which a reset recreating the route
  uses. The record notes the baseline's polarity before and after the edit, so undo and redo give it back too: before
  recreating any route, so the routes they create take it. They leave a polarity changed since, e.g. by a preset
  save.
- Setting an unchanged shared value which creates missing routes is recorded the same way. A route created or
  recreated, or given back its polarity, without its baseline moving, updates the active clip's sound.
- A linked MIDI CC edit is recorded for undo only once every clip has the CC, so one without memory for it leaves
  the redo history.
- An edit without memory for a snapshot is undone and redone by creating the route wherever it's missing, as the
  edit does. Undo without memory to note the routes for redo still restores the snapshot; redo then creates the
  route wherever it's missing.
- When a preset save moves a baseline, linked-edit undo records shift by the same amount, so undoing or redoing a
  linked edit still moves the baseline as much as the edit did.

### Reserving undo and redo

Undo and redo reserve what an action needs in `ActionLogger::revert()`, before any consequence of the action reverts
(`Consequence::reservePatching`), and hold it until the whole action has reverted. Without it, the undo or redo is
refused with nothing changed, keeping the action and the history where they were. It shows Too many patch cables
without a cable slot or shared strength slot, and Insufficient RAM without the memory.

| When the action | It reserves |
| --- | --- |
| Gives a clip a route, or takes one away | Memory to rebuild that clip's patching |
| Restores a route: a parameter snapshot's or clip value record's, a reset's redo, or a linked edit's undo or redo | A free cable slot as well |
| Deletes a route before creating others | Credit for that route's slot, for the routes created after it |
| Redoes a reset which recreated MIDI CCs | Room in each clip's CC array for all of them, which undo deleting a clip's only CC frees |
| Restores a row's parameters held in the song's backed-up managers, e.g. redoing a kit clip's creation | All of the above, for the row they go back to |
| Reverts a linked edit which had no memory for its route snapshot, so sets the value as a linked edit does | A free slot in each clip lacking the route. Clearing a route with a shared strength instead credits the slot of each route it deletes, as it does so before the action's later changes restore theirs |
| Restores a shared strength the owner's table has no slot for | A free slot in the table, or one at zero strength, counting those the action's clears zero first, and not those another of its changes restores |

A route an action deletes before creating others is one of these:

- one a reset's undo deletes;
- one whose snapshot or clip value record restores no automation, offset or baseline, e.g. redoing a reset which
  exchanged routes;
- one a linked edit added. The first linked edit of the action to revert deletes every linked edit's added routes
  before any restores one.

### Controls

#### Mod-encoder indicators

- While playback is stopped, indicators show the same layer as normal controls: the clip value with Track Link off,
  or the shared baseline with it on.
- During ordinary playback, linked indicators keep showing the shared baseline, rather than following each clip's
  different automation.
- Recording and explicit automation-region editing keep their automation indication. Unlinked playback shows the
  value playing of a clip playing its automation, and the clip value a turn edits of a clip selected while another
  plays. Every control reads this from one function (see [What a control shows](#what-a-control-shows)).
- A route or MIDI CC the clip lacks shows the value a turn of it edits.

#### Automation parameter editor

- Either mod encoder edits the clip-value layer when no pad is held or selected, with the same routing as in clip
  view: the clip value normally, the shared baseline with Track Link on, and clip-local automation during recording.
- Holding or selecting a pad still edits its automation region.
- The graph keeps the relative curve and moves with value edits. Its readout and LEDs show what every control shows
  ([What a control shows](#what-a-control-shows)).
- Drawing the selected parameter creates nothing: a route or MIDI CC the clip lacks draws no automation and shows the
  value a turn edits. With no pad selected, a turn of one with Track Link on goes to the shared baseline, which
  creates it in every clip once all of them have room, as a gold knob's does.
- A turn which leaves the knob position unchanged, e.g. past the end of the range, writes nothing, so a value
  saturated past the range keeps its hidden part.
- A patch route's knob position shows the strength rendering plays, even where its layered value exceeds it.
- After an edit the display and indicator show the value the parameter has, so a linked edit which failed, e.g.
  without a cable slot in another clip, leaves them where they were.
- With two pads selected, an encoder turn rewrites only the ramp between the endpoints, leaving the other endpoint
  whole.

#### MIDI Follow

- A controller following a parameter shows what every control does (`ParamCollection::getValueToShow()`, then
  `getValueForFollow()`):
  - during playback without Track Link, the value playing of an automated parameter whose clip is playing its
    automation, so a ring or motorised fader follows the automation. A clip selected while another plays shows its
    clip value;
  - otherwise the layer an incoming CC edits: the shared baseline with Track Link on, the clip value, or the live
    value while recording.
- An incoming CC is picked up from that value. One following the value playing sets the clip value under the curve so
  the curve plays the value sent (`setValueFromFollow()`), moving the rest of the curve with it, as a gold knob turn
  does. It's solved from the curve's whole offset, so a curve pushed past the range keeps what lies past it, and
  sending the same value again changes nothing.
- An edit of a route the clip lacks sends feedback for that route only.
- Feedback after an edit, from MIDI Follow, the gold knobs, the automation editor or a Sound Editor menu, reports the
  value the controller follows, which the parameter has, so a linked edit which failed, e.g. without a cable slot in
  another clip, doesn't move the controller, and a menu edit during playback doesn't send the clip value only for the
  next feedback to send the value playing. The patch cable strength menu reads the strength back after a linked
  edit, so a refused one shows, and the next turn starts from, the strength kept.

#### Other controls

- While a quantized stutter runs, its rate control edits the stutter's centred clip value, even with Track Link on.
- Expression controls and incoming expression remain live overrides, even with Track Link on.
- Non-automatable controls keep their automation restriction during region edits.

## Control access boundary

### Control API

Normal parameter controls call `ParamCollection::getValueForControl(id, context)` and
`setValueFromControl(value, parameterContext, position, length)`. The context needs a parameter ID and collection,
not an AutoParam pointer.

| Edit | Selects |
| --- | --- |
| A nonzero region length with a timeline | An explicit automation edit |
| With Track Link on | The shared baseline |
| Recording, or expression | Live automation input |
| Any other | The clip value |

- Baseline edits and unchanged clip values return before the dispatcher resolves AutoParam.
- Changed clip-value edits still access automation, for undo and effective-value notifications.
- Automation drawing in the editor calls `setValueForRegion` explicitly. Empty regions are skipped, including
  endpoint remainders at the smallest zoom, so drawing can't fall through to clip-value or shared-baseline editing.
- Fixed, MIDI and cable reads share the production `readControlValue` operation. Baseline and clip reads don't
  dereference AutoParam, and MIDI reads don't create missing CC entries.

### Render API

Audio rendering uses a separate read-only API, reading the resolved values described under
[Resolved render values](#resolved-render-values). Patching calls
`PatchCableSet::resolveForRender` once, then reads each cable with `resolvedStrength` and `resolvedRoute`.
`getStrengthForRender` does both for an isolated read.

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

## Making changes

These are the practices the parameter layers were built and reviewed with. Follow them for later changes, so the
code, its tests and this document stay consistent.

### Triaging an issue

1. **Reproduce it first.** Write a host test which fails on the current code, on the firmware the tests build (see
   [Tests](#tests) below). Where the code is below the hardware, e.g. the audio engine or a driver, trace it through
   the source instead, and say that it was traced.
2. **Decide where it comes from.** Compare against the code the change was based on:

   | The issue is | Then |
   | --- | --- |
   | Introduced by the parameter layers | Fix it in the commit that introduced it (see [History](#history)). |
   | Already in firmware before the parameter layers | Explain it, and fix it only if it's decided to. A fix goes in its own commit, before the parameter commits, so it isn't hidden among them. |
   | Deferred, either way | Add it to [Deferred issues](#deferred-issues), with why it was left and what a fix would take. |

3. **Look for the same bug elsewhere.** A finding is usually one instance of a pattern. Check:
   - every path to the same operation: menus, gold knobs, learned MIDI knobs, MIDI Follow, templates, the automation
     editor and recording;
   - both directions of undo, and a redo after it;
   - each owner: synths, kit rows, audio clips, MIDI and the song;
   - the clip being edited, its siblings, and the owner's backed-up managers;
   - fallback paths, e.g. an undo record without its route snapshot.

### Resolving it

- **Fix the cause, at the layer that owns the decision.** `ParamCollection` decides which layer a control edits;
  `Output::setPresetParameter()` makes linked edits; a `Consequence` reverts its own changes.
- **All or nothing.** An operation which can't complete must change nothing and report why: `TOO_MANY_PATCH_CABLES`
  without a cable slot, or a slot in the output's table of shared strengths, and `INSUFFICIENT_RAM` without memory.
  Check capacity and memory before changing anything, and reserve what the change will need:
  - patch cable slots and destination tables with a `PatchingReservation` (`addRoute()` for a route created, which
    says which of the two it lacks, `removeRoute()` for one deleted first);
  - MIDI CC room with `MIDIParamVector::reserve()`, counting every CC the operation creates.
- **Undo and redo check before they start.** A consequence reserves in `Consequence::reservePatching()`, which
  `ActionLogger::revert()` calls before the action leaves its list. Nothing may fail after that, as the logger then
  discards the earlier history. Count what each consequence needs in the order the action reverts them.
- **State derived from several consequences** updates in `Consequence::actionReverted()`, once all of them have
  reverted, as the tempo clock does.
- **Record only what the change changes.** An undo record holds the state its change replaces and nothing more, so
  undo and redo reflect the nature of the change and need no memory for state it leaves alone. An edit or reset of a
  clip value records the value (`ConsequenceClipValueChange`), not the curve a whole-parameter snapshot
  (`ConsequenceParamChange`) would copy.
- **Keep the audio path cheap.** Never allocate while rendering, or on a clip launch. Code that runs only on load,
  save, clone, undo/redo or an edit goes in SDRAM, through the linker script or `PLACE_SDRAM_TEXT`, which must never
  be used on code that can run while rendering. Render reads stay one load of a resolved value. Measure a change's
  cost in memory and CPU, including object sizes on ARM: a new member should use existing padding where it can.
- **Keep files compatible.** Bump the string version for a format change rather than reinterpreting an old one.
  Convert an old file's values as they're read, together with their nodes, before an output takes a baseline from
  them.
- **Don't widen the change.** Leave unrelated issues for their own change, and record them as deferred.

### Tests

- **The firmware itself.** The parameter and instrument tests build everything the firmware runs above its hardware
  (`tests/unit/firmware`). Only what's below it stands in, answering as with nothing connected; anything else fails
  if called. Never copy firmware code into a test, or stand in for firmware the tests can build.
- **Every fix gets a test which fails without it.** Check that by removing the fix, rebuilding and rerunning the test,
  then restoring the fix. A fix which can't be host-tested says so, and is checked by the ARM build.
- **Run out of memory everywhere.** For an operation which allocates, loop over every allocation point with
  `failAllocationAfter()`, or `failAllocationsAfter()` for containers which retry a smaller size, and check it either
  completes or changes nothing and reports the failure.
- **Check the history.** For undo and redo, check that a refused one returns false, shows the error, and keeps the
  action and the earlier history where they were.
- **Name tests as the behaviour they check,** as a sentence, e.g. `UndoingALinkedClearWithoutASlotForTheRouteIsRefused`,
  with a comment giving the case and why it matters.
- **Document them.** Add the test to its category in [the parameter tests' README](../../tests/unit/parameters/README.md),
  and to the bugs table there if it guards against a bug found.

### Documentation

- Update this document, and the tests' README, in the same commit as the behaviour they describe.
- Keep the structure: sections and subsections, tables for comparisons, bullets for lists. No long paragraphs.
- Describe the code as it is at that commit, not a later one.

### History

- Each fix goes into the commit that introduced the issue, so every commit stands on its own. A fix to behaviour
  already on `main` goes in a commit of its own, before the parameter commits.
- The review branch carries the same changes as incremental commits on top, with the same final tree.
- Every commit must pass on its own:

  | Check | Passes when |
  | --- | --- |
  | `clang-format` | It changes nothing in the commit's changed files. |
  | ARM build (`deluge`, Release) | It builds with no new warnings. |
  | Host tests (`UnitTests`, `InstrumentTests`, `ParameterTests`, and all of `ctest`), also under UBSan | They all pass. |
  | `clang-tidy` on the changed lines | It reports nothing new. |

- The instrument and parameter tests build only 32-bit, on Linux, as CI builds them. On macOS, run them in a Linux
  machine or container.

## Deferred issues

These were found in review, or while testing this work, and deliberately left for later.

### Behaviour firmware before the parameter layers already has

The parameter layers don't make these worse.

#### Rebuilding every clip's patching without memory

Changing a synth's mode in its menu rebuilds the patching of every clip sharing the sound
(`setupPatchingForAllParamManagers()`), as the filter modes decide which cables are usable. Each rebuild frees the
clip's old destination tables before allocating new ones, so a clip whose allocation fails is left without patching,
playing without modulation. Firmware before the parameter layers behaves the same.

The DX7 and sample templates, which rebuild the same way, reserve every clip's patching first (see
[Sound templates](#sound-templates)). The mode change could do the same, reserving every set before it starts and
refusing the change without the memory.

#### Older songs losing automation without memory

Reading a legacy (pre-layered) parameter's curve discards the reader's allocation failure (`ParamSet::readParam()`),
so a song whose nodes can't all be held loads with the curve shortened or gone and reports success. Saving it then
makes the loss permanent. The layered readers return the error, failing the load instead.

#### Duplicating a clip without memory

`ParamSet::beenCloned()` ignores each parameter's failure to copy its curve, so a clip duplicated without memory for a
curve's nodes silently has that parameter unautomated, while the duplication reports success.

#### Copying part of a ramp

Copying a region whose end falls between two nodes keeps the nodes inside it, plus one at its start when none is there
(`AutoParam::copy()`), but none at its end. Pasting a copy of part of a ramp therefore holds the last copied node's
value to the end of the region instead of ramping on to the value the curve had there.

#### Pasting automation

- A node a paste inserts before the region, to keep what played there, takes the value at the region's first tick
  rather than the value at its own tick. For patch cables this was hidden on main by comparing a cable's destination
  value with the clipboard's doubled cable value.
- A paste deletes the nodes in the region before inserting the copied ones, so one without memory for them leaves the
  region empty.

#### MIDI ramps stopping one CC value short

A MIDI clip decides whether a CC's value changed enough to send by truncating both values to seven bits
(`MIDIInstrument::valueChangedEnoughToMatter()`), while sending rounds. Two values the detector sees as equal can send
as different CC values, so a ramp's final step can be suppressed, leaving the external synth one value short until the
next change. Comparing with the sender's conversion would fix it.

#### JSON song files

Release firmware loads `.Json` song files but never writes them (`writeJsonFlag` is false), so these need hand-made or
development files:

- A song reloaded from JSON drops its clips, for reasons unrelated to parameters.
- MIDI CC parameters read from JSON don't open their object (`match('{')`). A fix was written but isn't part of this
  series.
- The parameter tables' readers check a value's type before reading it (`Deserializer::valueIsInteger()`,
  `valueIsString()`), and skip one of another type whole, e.g. a string, boolean or null where a number is written, so
  the parameters and fields after it still load. A number with a fraction or exponent reads as its integer digits.
- `JsonDeserializer` ends a value at any quote and doesn't handle escapes, and a value which ends early consumes its
  closing quote without marking the value read, so a malformed value can skip the next parameter.
- `JsonSerializer::writeAttributeHexBytes()` writes its key unquoted.

#### Undo after saving a song

In testing on the emulator, undo did nothing after the song had been saved between the edit and the undo, for any kind
of edit, on firmware without the parameter layers too. The cause wasn't investigated.

#### Automation view during recording

While recording automation, nodes the playhead records over after the last knob turn (`AutoParam::processCurrentPos()`)
aren't shown until the grid next redraws, e.g. when record is pressed, so the shape appears to change then. A fix
would flag such writes for the parameter shown, and have the automation view's 25 ms timer redraw the pads when
flagged, at most one grid redraw per 25 ms while recording.

### Design choices put off

#### Patch cables shared by a track's clips

Each clip, and each kit row of a clip, owns its own `PatchCableSet` of up to 32 routes, so clips sharing a sound can
have different routes. Most of the edge cases Track Link handles come from that: creating a linked route in every clip
and checking each has a free slot, reserving slots for undo and redo, preset saves creating routes in sibling clips
and backups, depth curves left unusable in a clip which lost the primary route, and the matching MIDI CC cases.

A track-wide route list, with each clip holding only its offset and automation for each route, would remove those
cases. It was deferred as a change in ownership of the same size as the parameter layers. It would need old songs'
differing routes merged on load, possibly past the 32-route limit, which would then apply per track rather than per
clip. Each clip would still need its own patching tables, skipping routes at zero in that clip, so launching a clip
doesn't allocate on the audio path. A smaller step would keep each clip's set but always give every clip of a sound
the same routes, as linked edits already do, so unlinked edits change only values.

#### Where baselines are saved

An output's baselines are saved once, on the instrument or sound (`presetPatchedParams`, `presetUnpatchedParams`,
`presetPatchCables` and `presetMidiValues`), as decimal values, separately from each clip's layered strings, with
route polarities by name (`presetPatchCablePolarities`). Putting the baseline into the clip strings would repeat it in
every clip and need a rule for which clip's copy wins on load; writing it in the same `1:` hex form as clip values is
possible. Left as it is for now.

#### Resolved values in a block of their own

- An unpatched set alone keeps its resolved render values in a 256-byte block of its own, so the set stays in the
  1 KB size class. That saves 768 bytes of internal heap per audio clip, kit clip and song: 29.4 KB on the audio-heavy
  Bnl Comm-Beta song (22 audio clips).
- That song renders 3.4% slower than on `main`, against +0.9% with the values in the set's 2 KB block, from about 3.5
  more L1 data misses a frame. They aren't reads of the resolved values: rendering those costs less than before. They
  fall on the outputs' and clips' fields `Song::renderAudio()` reads each render, e.g. the next output and active clip.
- A build keeping the values in the set's block, but making one unused 172-byte allocation for each set, has the same
  misses (2,716 cycles a frame, against 2,736 with the split). So any extra small allocation per clip moves later
  objects into colliding cache sets on this song. Giving the values a 512-byte block, beside the set rather than among
  the small objects, makes no difference either.
- Fitting the set and its values in one 1 KB block would avoid the extra allocation, but changes the layout too, so its
  effect on any one song can't be predicted. It needs 68 bytes less per set than the 1,084 the set and its values take:
  - packing the set's flags and sizes saves about 12;
  - in a set, each parameter's pointers to its clip value and its baseline can be derived from its index, 172 bytes
    each, but the classes holding them are shared by every collection and read while rendering;
  - an 8-byte clip value, from 12, would fit and save memory in every collection, but offsets wider than 33 bits would
    then saturate, losing part of a value pushed past the range by an extreme rebind.

#### Earliest compatible firmware

Layered songs record `earliestCompatibleFirmware="c1.4.0"`, so community firmware before 1.4.0 refuses them.
Development builds of 1.4.0 from before the layered format can't be told apart and would try to load them; that's
accepted. Such a build (`main` at `b6d9dafcdb`) loads a layered song without an error and plays it with other
parameter values: over five of the problem songs saved in the layered format, its render cost differed from this
firmware's by up to 15%, and its voice culls by up to 40%.
