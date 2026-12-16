capability: SEQUENCING
capability-order: 6
sub-capability: Sequencing (Note)
sub-capability-order: 2

# Make long note

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(GRID_UNLIT) + press(GRID)
```

Select two grid pads on the same row.

# Make long note across the next screen

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
press(GRID_UNLIT), turn(X), hold(X) + press(GRID)
```

Move to the next screen, then select the grid pad on the same row.

# Edit Note Repeat

#OFFICIAL #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(GRID_LIT) + press(Y) + turn(Y)
```

Adjusts selected note's repeats.

# Edit note velocity

#OFFICIAL #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(GRID_LIT) + turn(X)
```

Multiple notes can be selected. New notes default to the last velocity setting. Default velocity is 64, with a range of 1-127.

# Edit Note Probability or Iterance

#OFFICIAL #COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(GRID_LIT) + turn(SELECT)
```

```community
Official: Turn counter-clockwise to adjust probability. Turn clockwise to adjust iterance. In Official you can set a note to have probabilty or iterance but not both.

Community: A note can have both note probability and note iterance set.
- Hold a note and turn the select encoder left to enter note probability editing mode.
- Hold a note and turn the select encoder right to enter note iterance editing mode.
```

# Edit Note Probability or Iterance for group of notes

#OFFICIAL #COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(GRID_LIT) + turn(SELECT)
```

Multiple notes can be selected.

When probability is the same, all notes follow the action of the first note in the sequence.

- On 7SEG: A '.' signifies that a probability group exists.
- On OLED: The word "latching"signifies that a probability group exists.

```community
Official: Turn counter-clockwise to adjust probability. Turn clockwise to adjust iterance. In Official you can set a note to have probabilty or iterance but not both.

Community: A note can have both note probability and note iterance set.
- Hold a note and turn the select encoder left to enter note probability editing mode.
- Hold a note and turn the select encoder right to enter note iterance editing mode.
```

# Copy notes

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(LEARN) + press(X)
```

Copy applies to all notes in the vertical columns at the current zoom level, including notes not visible above and below the grid.

# Paste notes

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(SHIFT) + hold(LEARN) + press(X)
```

Paste applies to all notes in the vertical columns at the current zoom level, including notes not visible above and below the grid.

# Copy notes from selected rows

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(AUDITION) + hold(LEARN) + press(X)
```

Hold one or more audition pads while copying to copy only the notes in those rows.

# Cross screen editing, real time note cloning

#OFFICIAL #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
press(CROSS)
```

Cross-screen mode is linked to zoom level. Turn it on or off if you want to apply changes at different zoom levels.

# Add instrument / row to kit

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + press(KIT), turn(SELECT), press(SELECT)
```

Hold an empty audition pad (above the last row) to add a new row, then scroll to a sample. On an existing row this replaces that row's sound instead. Press Back to go up one folder level.

# Shift all notes horizontally

#OFFICIAL #SYNTH #KIT #MIDI #CV #AUDIO #AUTOMATION

```shortcut
hold(Y) + turn(X)
```

Shifts all clip notes horizontally left or right. In Automation View it shifts the selected parameter's automation instead. In audio clips it shifts the clip's automation, but only when "Settings > Defaults > Automation > Shift" is off.

# Shift all notes horizontally (holding Clip)

#OFFICIAL #SYNTH #KIT #MIDI #CV #AUDIO #AUTOMATION

```shortcut
hold(X) + hold(CLIP) + turn(X)
```

Works the same as holding Vertical and turning Horizontal. Press and hold Horizontal before Clip, because pressing Clip on its own opens or closes Automation View.

# Clear clip

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(X) + press(BACK)
```

# Change clip color

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(SHIFT) + turn(Y)
```

# Change row color - instrument row in kit

#OFFICIAL #KIT

```shortcut
hold(SHIFT) + hold(AUDITION) + turn(Y)
```

# Reorder kit clip row up or down

#OFFICIAL #KIT

```shortcut
hold(AUDITION) + hold(LAUNCH) + turn(Y)
```

# Nudge individual note horizontally

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(GRID_LIT) + hold(X) + turn(X)
```

# Mute / unmute note row

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
press(LAUNCH)
```

Press a row's launch (mute) pad in clip view to mute or unmute that note row.

# Edit Note Fill

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(GRID_LIT) + press(SYNC)
```

Each press cycles the held note's fill setting through OFF, NOT FILL and FILL. In the Note Velocity Editor, hold the note's top lit pad. Requires SETTINGS > COMMUNITY FEATURES > SYNC SCALING ACTION set to FILL.

# Set MPE expression for a note

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(GRID_LIT) + press(EXTERNAL)
```

Hold a note's pad, then play the same note on a connected MPE controller and apply the expression (for example pressure). When you release, the expression is recorded into the held note.

# Clip play direction

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(SHIFT) + press(PLAY_DIRECTION)
```

Hold Shift and press the fifth pad in the top row to open the play direction menu. The pad may not be labelled on the grid.

# Note row play direction

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(AUDITION) + press(PLAY_DIRECTION)
```

Opens the play direction menu for the held row: FORWARD, REVERSED, PING-PONG or NONE (follow the clip). While the menu is open, press other audition pads to set their rows too.

# Euclidean - adjust selected note row events / notes

#OFFICIAL #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + hold(Y) + turn(Y)
```

Adds or removes Euclidean events / notes in the selected row.

# Euclidean - adjust selected note row length

#OFFICIAL #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + turn(X)
```

Changes the length of the currently selected note row.

# Euclidean - rotate selected note row events or notes

#OFFICIAL #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + press(X) + turn(X)
```

Rotates the selected note row horizontally.

# Quantize / humanize

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(AUDITION) + turn(TEMPO)
```

Turn clockwise to quantize or counter-clockwise to humanize the held row. Push and turn the Tempo knob to apply to all rows. Requires SETTINGS > COMMUNITY FEATURES > QUANTIZE (on by default).

# Enter Note Velocity Automation View

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + press(VELOCITY_PATCH_SOURCE)
```

Opens the note velocity automation view from Instrument Clip View or Automation View.

# Select Note Row in Note Velocity Automation View

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
press(AUDITION)
```

Selects the current note row in the note velocity automation view.

# Select Note Row in Note Velocity Automation View with Vertical Encoder

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
turn(Y)
```

Alternative way to select a different note row in the note velocity automation view.

# Edit Note Row Probability or Iterance

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + turn(SELECT)
```

Adjusts the selected note row's probability and/or iterance. All note's in the note row will be set with the same value.

```community
Official: Turn counter-clockwise to adjust probability. Turn clockwise to adjust iterance. In Official you can set a note row to have probabilty or iterance but not both.

Community: A note row can have both note probability and note iterance set.
- Hold audition pad and turn the select encoder left to enter note probability editing mode.
- Hold audition pad and turn the select encoder right to enter note iterance editing mode.
```

# Note Row Length (Velocity Editor)

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + turn(X)
```

Changes the length (number of steps) of the selected note row while in the Note Velocity Editor.

# Edit Note Row Fill

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + press(SYNC)
```

Adjusts the selected note row's fill setting when the Community Feature is enabled. All note's in the note will row will be set with the same value.

# Enter Note Editor

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(GRID_LIT) + press(SELECT)
```

Opens the note editor menu for the held note.

# Exit Note Editor

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
press(BACK)
```

Exits the note editor menu.

# Switch Note Editor menu page

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
press(CROSS)
```

While the Note Editor menu is open, switches between its pages (for example to the parameter lock page).

# Enter Note Row Editor

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + press(SELECT)
```

Opens the note row editor menu for the held note row.

# Exit Note Row Editor

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
press(BACK)
```

Exits the note row editor menu.

# Transpose clip by octave (Velocity Editor)

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(Y) + turn(Y)
```

Transposes the whole clip by an octave while in the Note Velocity Editor, the same as in clip view.

# Clear Selected Note Row

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(X) + press(BACK)
```

Clears the notes in the currently selected note row.

# Rotate Note Row

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(Y) + turn(X)
```

Rotates the selected note row horizontally in velocity editor.

# Quantize or Humanize Notes

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(AUDITION) + press(TEMPO) + turn(TEMPO)
```

Adjusts note quantize or humanize amount in the velocity editor. Pushing the Tempo knob while turning applies it to all rows (QUANTIZE ALL); turn without pushing to affect only the held row.

# Fold all rows in Note Velocity Editor

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
press(ENTIRE)
```

Folds every note row into one velocity lane, each row in its own colour. Pressing a pad sets the velocity of every note starting on that step; pressing two pads in different columns ramps between them. Press Affect Entire again to unfold.

# Fine-tune step velocity (folded Note Velocity Editor)

#COMMUNITY #SYNTH #KIT #MIDI #CV #AUTOMATION #AUTOMATION_VELOCITY

```shortcut
hold(GRID_LIT) + turn(X)
```

While the Note Velocity Editor is folded, hold a step and turn Horizontal to adjust the velocity of every note starting on that step.

# Transpose screen

#COMMUNITY #CLIP #SYNTH #MIDI #CV

```shortcut
hold(X) + turn(Y)
```

# Transpose screen in octave

#COMMUNITY #CLIP #SYNTH #MIDI #CV

```shortcut
hold(X) + press(Y) + turn(Y)
```

# Save Pattern

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(SAVE) + press(X)
```

Saves the notes on the current screen to a pattern file. In a kit, Affect Entire on saves the whole kit, off saves the selected row.

# Load Pattern

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(LOAD) + press(X)
```

Loads a pattern from a pattern file. In a kit, Affect Entire on loads a whole-kit pattern, off loads into the selected row.

# Preview Pattern

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(PLAY)
```

In the pattern load browser, hold Play to hear the highlighted pattern before loading it.

# Load Pattern without Overwriting Notes

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(LOAD) + hold(CROSS) + press(X)
```

Opens the pattern browser. The loaded pattern is pasted on top of the existing notes instead of replacing them.

# Load Pattern without Scaling

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(LOAD) + hold(SCALE) + press(X)
```

Loads a pattern without scaling the original file.

# Paste Loaded Pattern

#COMMUNITY #SYNTH #MIDI #CV #KIT

```shortcut
hold(SHIFT) + hold(LEARN) + press(X)
```

Pastes the clipboard, which holds the last loaded pattern or copied notes.

# Gentle Paste

#COMMUNITY #SYNTH #MIDI #CV #KIT

```shortcut
hold(SHIFT) + hold(CROSS) + press(X)
```

Pastes the clipboard (copied notes or a loaded pattern) on top of the existing notes instead of replacing them.

# Toggle Randomizer Lock

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(SHIFT) + press(RANDOM_PATCH_SOURCE)
```

# Edit Randomizer Note Probability

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(SHIFT) + press(NOTE_PATCH_SOURCE)
```

# Edit Randomizer Velocity Spread

#COMMUNITY #SYNTH #KIT #MIDI #CV

```shortcut
hold(SHIFT) + press(VELOCITY_PATCH_SOURCE)
```

# Transpose clip by octave

#OFFICIAL #SYNTH #MIDI #CV

```shortcut
hold(Y) + turn(Y)
```

# Transpose current clip by semitone (scale off)

#COMMUNITY #SYNTH #MIDI #CV

```shortcut
hold(SHIFT) + hold(Y) + turn(Y)
```

# Transpose current clip by scale step (scale on)

#OFFICIAL #COMMUNITY #SYNTH #MIDI #CV

```shortcut
hold(SHIFT) + hold(Y) + turn(Y)
```

Moves every note in the current clip up or down one step of the current scale. Other clips are not affected.

# Move held notes by a semitone (accidentals)

#COMMUNITY #SYNTH #MIDI #CV

```shortcut
hold(GRID_LIT) + hold(SHIFT) + turn(Y)
```

In a scale mode clip, hold one or more note pads, hold Shift and turn the vertical encoder to move the held notes up or down a semitone, out of the scale (as an accidental) or back into it. Nothing moves if a note would land on another note. Without a note held, Shift + turning vertical changes the clip colour.
