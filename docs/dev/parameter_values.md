# Parameter value layers

Fixed parameters resolve their value from three layers: an output's baseline, the clip's offset from it, and the
clip's automation relative to the clip value. This document describes how they're stored, edited, saved and read.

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
| Code needing a value had to reach into the AutoParam | It held the only value | Each layer can be read without an AutoParam (`getClipValueStorage(id)`, the owner's `getPresetValue()`), and rendering reads an unautomated parameter's clip value directly |
| An automation curve couldn't be moved up or down as a whole | Nodes held absolute values, and a knob turn only overrode the curve until its next node | Nodes are offsets from the clip value, so changing the clip value shifts the whole curve without rewriting it |
| Automation irreversibly replaced the value the preset had given | Playback wrote the curve into the only value, so the value from before the automation was lost | The clip value is kept separately from the curve, and the preset's value separately again, as the owner's baseline. Automation never changes either |
| Deleting automation kept the value of the last node played | The current value stayed where playback left it | Deleting automation reveals the clip value from before the automation |
| A saved song's value depended on where playback was | Songs saved the current value, wherever the curve had taken it | Songs save the clip value, and the curve as offsets from it |
| The parameters of all clips of a track couldn't be edited together | Each clip owned its values independently, with no shared preset value | Each output or sound drum owns its baselines, and each clip holds only its offset from them |
| Nothing could restore a clip's values to the preset's | Nothing recorded which values had come from the preset | Baselines record the preset's values |

### Before and after

| | Before | After |
| --- | --- | --- |
| Values per parameter | One current value | A baseline, a clip value (the baseline plus an offset), and an automation offset |
| The preset's values | Copied into each clip, then forgotten | Kept by the output or sound drum, as baselines |
| Automation nodes | Absolute values | Offsets from the clip value |
| A knob turn on an automated parameter, outside recording | A temporary override until the next node | Sets the clip value, moving the curve with it |
| Automation playback | Overwrites the current value | Changes only the automation offset |
| Deleting automation | Keeps the last value played | Reveals the clip value |
| Reading a value | Through `AutoParam::getCurrentValue()` | Each layer directly, or the evaluated value |
| Song files | The current value and absolute nodes | A versioned string of the clip value and node offsets, and baselines saved with the output |

## Values

- Fixed parameter sets own their clip values independently from AutoParam.
- Outputs and sound drums keep their loaded patched and unpatched baselines, allocated in SDRAM on first use, out of
  the object, as they're only read when a value changes outside playback.
- Each clip offset is stored normally as two int32 endpoints, and evaluated with signed 64-bit arithmetic. A second
  pointer tag allows a wider offset in the same two words, when detaching or rebinding must preserve a saturated
  value.
- Automation nodes store offsets from the clip value in memory, packed into 56 signed bits so each node stays
  12 bytes. Editing the clip value shifts the relative curve, and deleting automation reveals the clip value.
- Cloning with automation, and undo, preserve the clip value and relative curve. Cloning without automation keeps
  the source's effective value as the new clip value.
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

| Control | Edits |
| --- | --- |
| Normal menus and unselected mod encoders | The clip value |
| Recording, and explicit selected-region edits | Automation |
| Expression controls | A live override, rather than shifting the clip value and automation curve |

Stopped indicators show the clip value.

## Persistence

### Song files

- Each fixed and expression parameter's whole state is one versioned string, keyed by name: `1:`, its unclamped clip
  value, then each node's position, with bit 31 set if it's interpolated, and its offset from the clip value.
- A value is 8 hex digits, or `w` and 16 digits for one which doesn't fit in 32 bits.
- Each string is written from a copy of the parameter taken first, as writing can run playback and MIDI input.
- Older firmware doesn't read these strings, as with newer note data, so songs give community firmware 1.4.0 as the
  earliest compatible firmware, and earlier firmware refuses to load them.
- Output baselines are written keyed by name. A fixed parameter without one takes the value of the first clip bound
  to the output.
- Existing files use their saved values as the baseline.

### Preset files

- Preset files keep the legacy attributes, holding effective values.
- Loading a preset establishes a new baseline from its saved sound.

### Saving a preset

After a successful instrument preset save, its saved values become the in-memory baseline.

| Saved with the preset | Values | Undo records |
| --- | --- | --- |
| The saved clip or drum row | Kept | Unchanged |
| Every other clip, drum row and backup of the owner | Keep their offsets and relative curves, so they move with the new baseline | Earlier edits shift by the same amount, so undoing one restores its earlier offset against the new baseline |

- The owner's backed-up managers, such as removed kit rows, are bound too, and gain any parameter the save adds to
  its clips.
- Saving a kit row as a sound preset rebases that drum the same way.
- The rebase is all or nothing: storage for every parameter is prepared first, and if that fails no baseline
  changes. The file is still saved and the error is reported.
- Preset saving temporarily records the exact values serialized (12 bytes per entry on ARM, plus array capacity),
  then releases the record. Automation advancing during SD IO therefore can't change the new baseline.
- Entries are keyed by collection address and parameter ID, not by the parameter's own address, because file IO
  runs the audio and MIDI routines, which can move parameter storage.
- Saving a song doesn't change the song baseline.

## Validation and costs

The CppUTest suites compile production code. They cover the value model, node evaluation and attribute IO; full UI
and audio behaviour needs emulator testing.

### Memory

| Item | Size on ARM | Notes |
| --- | --- | --- |
| `AutoParam` | 8 bytes | |
| Clip value | 12 bytes | |
| Curve runtime value | 24 bytes | The full-width offset, its cached base and result, and the baseline version it was evaluated against |
| `ParamNodeVector` | 96 bytes | Before allocator rounding |
| Automation node | 12 bytes | |

- Automation playback state is allocated with the curve. The binding and standalone value stay with `AutoParam`.
- Undo keeps live interpolation and override context while exchanging curve ownership.
- A parameter manager's fixed collections share one allocation.
- Shared audio getters limit duplicated layer-resolution code.
- Render reads with parameter-manager context can use its existing automation summary to read the clip value
  directly for an unautomated parameter. No pointer to that movable summary is kept in the parameter set.

### Evaluating curves

- A curve reuses its evaluated value while the global baseline version (`parameter_baseline_epoch`) is unchanged, so
  automation ticks and render reads of automated parameters don't read the clip or baseline layers. Nor do
  playback's node events and changes of play position, which take the base the curve was evaluated against
  (`getNodeBaseForPlayback()`).
- `ClipParamValue` edits, binding changes and baseline writes advance the version. Code that writes baseline storage
  directly must call `parameterBaselinesChanged()`.
- Attaching, copying or structurally editing a curve marks its evaluation as unchecked, so an emptied curve reads as
  unautomated.

### Code placement

- Code that runs only on load, save, clone, undo/redo or a user edit is placed in SDRAM with `PLACE_SDRAM_TEXT`, as
  GUI code is, leaving internal RAM for the audio path.
- `PLACE_SDRAM_TEXT` must never be used on code that can run while rendering.

## Control access boundary

### Control API

Normal parameter controls call `ParamCollection::getValueForControl(parameterContext)` and
`setValueFromControl(value, parameterContext, position, length)`. The context includes AutoParam, but fixed-parameter
reads of the clip value don't dereference it.

| Edit | Selects |
| --- | --- |
| A nonzero region length with a timeline | An explicit automation edit |
| Recording, or expression | Live automation input |
| Any other | The clip value |

- Unchanged clip values return before the dispatcher resolves AutoParam.
- Changed clip-value edits still access automation, for undo and effective-value notifications.
- Automation drawing in the editor calls `setValueForRegion` explicitly. Empty regions are skipped, including
  endpoint remainders at the smallest zoom, so drawing can't fall through to clip-value editing.
- Fixed-parameter reads use the production `readControlValue` operation. Baseline and clip reads don't dereference
  AutoParam.

### Render API

Audio rendering uses a separate read-only API. Both render routes use the automation summary to avoid touching
AutoParam for unautomated parameters.

| Route | For | Cost |
| --- | --- | --- |
| `ParamManager::getPatchedValueForRender`, `getUnpatchedValueForRender` | Isolated reads | Out-of-line calls, which keep call sites compact |
| `patchedRenderValues()` or `unpatchedRenderValues()` once, then the returned reader's `get()` | Repeated reads within a render operation | Include `param_set.h` where `get()` is called, so it can inline |

- Benchmark hot callers before replacing compact calls: extra inlined code and longer-lived references can increase
  cache misses and register pressure.
- Only ParamManager can construct a `ParamRenderValues` reader, pairing the set with its own automation summary. The
  raw ParamSet render accessor is private.
- The reader is a live view, not a value snapshot: it mustn't outlive collection replacement, cloning or song
  loading. It adds no persistent parameter storage.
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
  production implementations, not copies, and have no test-only friendship.
- C++ assertions check the inaccessible constructors, private setters, immutable live data view and hidden node
  storage.
- The interfaces contain only transient references and inline forwarding methods. They add no per-parameter fields
  or virtual dispatch, and compile-time size and layout assertions keep AutoParam's two-pointer representation.
- As elsewhere in the firmware, these boundaries don't defend against deliberate `const_cast` or
  `reinterpret_cast` misuse, or against independently modifying an owner's ClipParamValue.
