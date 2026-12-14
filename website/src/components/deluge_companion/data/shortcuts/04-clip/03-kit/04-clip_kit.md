capability: CLIP
capability-order: 5
sub-capability: Clip (Kit)
sub-capability-order: 3

# Create new kit

#OFFICIAL #KIT

```shortcut
hold(SHIFT) + press(KIT)
```

# View kit preset browser

#OFFICIAL #KIT

```shortcut
hold(LOAD) + press(KIT)
```

# Change kit preset

#OFFICIAL #KIT

```shortcut
turn(SELECT)
```

Changes the current kit preset.

# Save kit preset

#OFFICIAL #KIT

```shortcut
hold(SAVE) + press(KIT), turn(SELECT), press(SELECT)
```

# Clone kit preset

#OFFICIAL #KIT

```shortcut
hold(LOAD) + press(KIT), turn(SELECT), hold(LOAD), menu(CLONE), press(SELECT)
```

A single preset can only appear in one active clip, so clone the original preset for multiple instances in the same song. It is good practice to clone first when tweaking to avoid affecting interdependent songs.

# Load sample into a kit row

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + press(LOAD), turn(SELECT), press(SELECT)
```

Scroll to a sample and press Select. Shift + Browse/Grid shortcut on an existing row can also open the browser.

# Load sample into a kit row silently

#OFFICIAL #KIT

```shortcut
hold(SHIFT) + hold(AUDITION) + press(LOAD), turn(SELECT), press(SELECT)
```

# Load all samples from folder to kit

#OFFICIAL #KIT

```shortcut
hold(SHIFT) + press(KIT), turn(SELECT), hold(SELECT), menu(LOAD_ALL), press(SELECT)
```

Scroll to the parent folder of the samples you want, or to a sample within the folder, then hold Select (long press) to open the menu and choose LOAD ALL. Only works in a new kit that has just one row.

Beware of CPU and memory overhead when loading large amounts of samples into kits. Keep KIT files minimal for best performance. This does not apply to multi-sampled synths.

# Slice sample

#OFFICIAL #KIT

```shortcut
hold(SHIFT) + press(KIT), turn(SELECT), hold(SELECT), turn(SELECT) + menu(SLICE), press(SELECT), turn(SELECT), press(SELECT)
```

Scroll to a sample, choose SLICE, then select the number of slices from 2-256.

You can add more samples to sliced kits, but not more slices to existing kits. Only one sliced sample per kit is possible.

# Setting up choke group

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + press(VOICE_POLYPHONY), turn(SELECT), menu(CHOKE), press(SELECT)
```

Select CHOKe. When playing, this stops all other notes in the same kit that are set to the same choke group.

# Rename kit row or instrument

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + press(NAME)
```

Shift + Name pad also renames the selected row.

# Delete kit row

#OFFICIAL #KIT

```shortcut
hold(GRID) + press(SAVE)
```

Hold a grid pad for the row you want to delete, then press Save/Delete. The kit must have at least two rows.

# Save kit row as synth preset

#COMMUNITY #KIT

```shortcut
hold(AUDITION) + press(SAVE)
```

Saves the sound of the auditioned kit row as a synth preset. Only works on rows containing a sound (not MIDI/CV rows).

# MIDI note output in a kit clip

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + press(MIDI)
```

Multiple MIDI channels or notes can be set on each row of a kit.

# MIDI note output in a kit clip: MIDI channel assign

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + turn(LOWER_PARAM)
```

# MIDI note output in a kit clip: MIDI note value

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + turn(UPPER_PARAM)
```

# Randomize drum sample (selected drum)

#COMMUNITY #KIT

```shortcut
hold(LOAD) + press(RANDOM_PATCH_SOURCE)
```

Randomizes the sample or preset for the selected row.

# Randomize drum sample (multiple selected)

#COMMUNITY #KIT

```shortcut
hold(LOAD) + hold(AUDITION) + press(RANDOM_PATCH_SOURCE)
```

# Randomize all active drums

#COMMUNITY #KIT

```shortcut
hold(LOAD) + hold(ENTIRE) + press(RANDOM_PATCH_SOURCE)
```

# Delete unused kit rows

#COMMUNITY #KIT

```shortcut
hold(KIT) + hold(SHIFT) + press(SAVE)
```

# Manual Slicing (Lazy Chop)

#COMMUNITY #KIT

```shortcut
press(X)
```

While in Slice Menu.

Lazy chop allows the grid pads to manually chop the sample into slices. Press the green pad to start and lower pads to capture slices on the fly.

# Lazy Chop - add slice

#COMMUNITY #KIT

```shortcut
press(GRID_LIT), press(GRID_UNLIT)
```

Press the first (green) pad in the lower half of the grid to play the sample, then press an unlit lower pad while it plays to add a slice at that point.

# Lazy Chop - delete slice

#COMMUNITY #KIT

```shortcut
hold(GRID_LIT) + press(SAVE)
```

Deletes the held slice. Turning Select anticlockwise removes slices from the end.

# Lazy Chop - adjust slice

#COMMUNITY #KIT

```shortcut
press(GRID_LIT), turn(X), turn(Y)
```

Press a slice pad to select it, then turn Horizontal to move its start point (hold Shift for finer steps) or turn Vertical to transpose it.

# Lazy Chop - confirm slices

#COMMUNITY #KIT

```shortcut
press(SELECT)
```

Creates one kit row per slice. Press Back to cancel instead.

# Kit clip affect all - first select parameter

#OFFICIAL #COMMUNITY #KIT

```shortcut
hold(SHIFT) + press(GRID), hold(ENTIRE) + turn(SELECT)
```

Applies to all rows in a kit. Holding Affect Entire while changing a row setting in the sound editor (for example MAX VOICES, PRIORITY, LOCK RANDOMIZER or a sound template) also applies it to every row.

# Select kit / instrument row silently

#OFFICIAL #KIT

```shortcut
hold(SHIFT) + press(AUDITION)
```

The row is selected and the instrument or sample name flashes on the LCD, but no note sounds. You can then modify parameters, change presets, and so on.

# Load synth preset into a kit row

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + press(SYNTH)
```

Hold the row's audition pad and press Synth to browse synth presets and load one as that row's sound.

# CV gate output in a kit clip

#OFFICIAL #KIT #CV

```shortcut
hold(AUDITION) + press(CV)
```

Turns the row into a gate output row.

# CV gate output in a kit clip: gate channel assign

#OFFICIAL #KIT #CV

```shortcut
hold(AUDITION) + turn(LOWER_PARAM)
```
