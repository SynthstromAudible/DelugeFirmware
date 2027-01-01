capability: CLIP
capability-order: 5
sub-capability: Clip (Melodic)
sub-capability-order: 2
sub-sub-capability: Clip (Synth)
sub-sub-capability-order: 1

# Create new synth

#OFFICIAL #COMMUNITY #SYNTH

```shortcut
hold(SHIFT) + press(SYNTH), turn(SELECT), press(SELECT)
```

Opens a list of synth modes: turn Select to highlight one and press Select to create the synth, or press Back to cancel. In a kit, hold a row's audition pad as well to put the new synth on that row.

# View synth preset browser

#OFFICIAL #SYNTH

```shortcut
hold(LOAD) + press(SYNTH)
```

# Change synth preset

#OFFICIAL #SYNTH

```shortcut
turn(SELECT)
```

Changes the current synth preset.

# Clone synth preset

#OFFICIAL #SYNTH

```shortcut
hold(LOAD) + press(SYNTH), turn(SELECT), hold(LOAD), menu(CLONE), press(SELECT)
```

A single preset can only appear in one active clip, so clone the original preset for multiple instances in the same song. It is good practice to clone first when tweaking to avoid affecting interdependent songs.

# Save synth preset

#OFFICIAL #SYNTH

```shortcut
hold(SAVE) + press(SYNTH), turn(SELECT), press(SELECT)
```

# Create DX7 Synth

#COMMUNITY #SYNTH

```shortcut
hold(MOD_CUSTOM1) + press(SYNTH)
```

With the DX7 community feature enabled, this creates a new DX7 synth.

# Open DX7 menu

#COMMUNITY #SYNTH

```shortcut
hold(SHIFT) + press(OSC_TYPE), press(SELECT)
```

When oscillator 1's type is DX7, press Select on its TYPE setting to open the DX7 menu: load a DX7 .syx file, DX7 PARAMETERS, or ENGINE VERSION.

# Edit DX7 parameters

#COMMUNITY #SYNTH

```shortcut
turn(X), turn(SELECT)
```

In the DX7 parameter editor, turn Horizontal to move between parameters (hold Shift to jump to the same parameter on the next operator) and turn Select to change the value. The grid pads jump straight to a parameter: one row per operator, with global parameters on the bottom two rows.

# Chromatic sample - same sample, different pitches (on new synth)

#OFFICIAL #SYNTH

```shortcut
hold(AUDITION) + press(LOAD), press(SELECT), turn(SELECT), press(SELECT)
```

Press Select once to load as a chromatic sample: the same sample is used at different pitches.

Deluge detects the pitch of provided samples regardless of filename, though for multi-samples it is best to order samples on the SD card from low to high where possible.

# Basic sample - load sample with no pitch detection

#OFFICIAL #SYNTH

```shortcut
hold(AUDITION) + press(LOAD), press(SELECT), turn(SELECT), hold(SELECT), turn(SELECT) + menu(BASIC), press(SELECT)
```

Hold Select and turn to choose BASIc, which loads a sample with no pitch detection.

# Multi-sampling

#OFFICIAL #SYNTH

```shortcut
hold(AUDITION) + press(LOAD), press(SELECT), turn(SELECT), hold(SELECT), menu(MULTISAMPLES), press(SELECT)
```

Scroll through folders to select a sample or parent folder for multi-samples. Hold Select and turn to choose MULTi for multi-sampling.

# Edit multisample ranges

#OFFICIAL #SYNTH

```shortcut
hold(SHIFT) + press(GRID), turn(X), turn(SELECT)
```

On a multisampled oscillator, Shift + the oscillator's Browse pad (third pad down in the first two columns) shows the list of note ranges. Turn Horizontal to pick a range's lower or upper note, then turn Select to move it. Shift + turn Select inserts a new range, and Shift + Save deletes the selected range.

# Record sample into an oscillator

#OFFICIAL #SYNTH #KIT

```shortcut
hold(SHIFT) + press(GRID), press(RECORD)
```

Shift + the oscillator's Record pad (fourth pad down in the first two columns), or RECORD TO SAMPLE in the oscillator menu, opens the recorder. Recording starts straight away, or when the input passes the threshold if threshold recording is on. Press Record, Select or Back to stop.

# Single cycle waveforms

#OFFICIAL #SYNTH

```shortcut
hold(AUDITION) + press(LOAD), press(SELECT), turn(SELECT), hold(SELECT), turn(SELECT) + menu(SINGLE_CYCLE), press(SELECT)
```

Single-cycle waveforms should be under 20ms. Deluge automatically transposes to C and sets loop mode. Use the SINGle option to force samples into this mode.

# External oscillator sound source

#OFFICIAL #SYNTH

```shortcut
hold(SHIFT) + press(OSC_TYPE), turn(SELECT) + menu(OSCILLATOR_INPUT), press(SELECT)
```

Use an external input as an oscillator source by selecting IN. You can pitch-shift around the source or play chords with several sequenced notes at once. A stereo-to-mono adapter can feed one source to OSC1 INL and another to OSC2 INR.
