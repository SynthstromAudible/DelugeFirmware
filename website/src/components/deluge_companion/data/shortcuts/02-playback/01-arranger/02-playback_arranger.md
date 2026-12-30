capability: PLAYBACK
capability-order: 3
sub-capability: Playback Mode (Arranger)
sub-capability-order: 1

# Switch between session and arranger view

#OFFICIAL #ARRANGER #SESSION

```shortcut
press(SONG)
```

In session view, press Song to go to arranger view. In arranger view, press Song to go back to session view.

# Add clip into arranger

#OFFICIAL #ARRANGER

```shortcut
press(GRID_UNLIT)
```

# Change / select instance's clip

#OFFICIAL #ARRANGER

```shortcut
hold(GRID_LIT) + turn(SELECT)
```

This command is fundamental to arranger principles. You can switch between Arranger only clips (white) or Clips assigned to different Sections in Session View.

# Delete clip instance from arranger (left-most clip grid button)

#OFFICIAL #ARRANGER

```shortcut
press(GRID_LIT)
```

The fully lit left-most grid button deletes the instance from arranger only. This can be undone and redone.

# Clear arranger clips (all clip instances)

#OFFICIAL #COMMUNITY #ARRANGER

```shortcut
hold(X) + press(BACK)
```

```community
In the community firmware, you can decide whether automation should be cleared together with clips by toggling the automation default setting: Settings > Defaults > Automation > Clear.
```

# Move clip instance horizontally

#OFFICIAL #ARRANGER

```shortcut
hold(GRID_LIT) + turn(X)
```

# Move row vertically

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + turn(Y)
```

# Change instance length of clip

#OFFICIAL #ARRANGER

```shortcut
hold(GRID_LIT) + press(GRID)
```

Used to shorten as well as lengthen clip instances.

# Mute / unmute track

#OFFICIAL #ARRANGER

```shortcut
press(LAUNCH)
```

Mute/unmute a track.

# Audition track

#OFFICIAL #ARRANGER

```shortcut
press(AUDITION)
```

Audition a synth's root note or a kit row instance.

# Solo track

#OFFICIAL #ARRANGER

```shortcut
hold(X) + press(LAUNCH)
```

Mute pads turn blue. You can solo more than one track at the same time. Press the blue mute pad to unsolo.

# Enter clip (anything besides left-most grid button)

#OFFICIAL #ARRANGER

```shortcut
press(GRID_LIT)
```

Click on the instance tail only. Pressing Play after entering a clip this way continues arranger playback from the start of that clip.

# Scroll timeline with progress bar

#OFFICIAL #ARRANGER

```shortcut
press(CROSS)
```

Toggles automatic scrolling so the view follows the playhead (the Cross button lights when on). It can be toggled with playback stopped and takes effect once playback runs.

# Start arranger playback from current screen

#OFFICIAL #ARRANGER

```shortcut
hold(X) + press(PLAY)
```

Playback begins from the left-most visible column.

# Start / Restart arranger playback from a held arranger clip pad

#COMMUNITY #ARRANGER

```shortcut
hold(GRID_LIT) + press(PLAY)
```

```community
Hold a clip pad in arranger view and press play to start or restart playback from that clip.
```

# Make clip instance unique (white)

#OFFICIAL #ARRANGER

```shortcut
hold(SHIFT) + press(GRID_LIT)
```

Press any pad of the instance. The colored instance turns white to indicate a unique instance. It contains note and parameter data too.

# Copy clip from arranger to song mode, eg to save white instance as its own clip

#OFFICIAL #ARRANGER

```shortcut
hold(GRID_LIT) + press(SONG), turn(Y)
```

Useful for saving a white instance as its own clip. You can scroll before releasing to place the instance.

# Copy clip from song to arranger mode

#OFFICIAL #ARRANGER

```shortcut
hold(GRID_LIT) + press(SONG), turn(X)
```

You can scroll before releasing to place the instance.

# Insert / delete time; applies to currently visible screen (clockwise: insert; counter: delete)

#OFFICIAL #ARRANGER

```shortcut
hold(SHIFT) + turn(X)
```

Applies to the currently visible screen. Notes falling off the left side are deleted. Press Back to undo.

# Enable loop play mode from arranger to song mode

#OFFICIAL #ARRANGER #SESSION

```shortcut
press(SONG), press(AUDITION)
```

While the arrangement is playing, switch to Song view and press an audition (section) pad or a launch pad. Playback switches from the arrangement to session clip looping. Pressing an audition pad in arranger view only auditions the track.

# Disable loop play mode from arranger to song mode

#OFFICIAL #ARRANGER

```shortcut
hold(X) + press(PLAY)
```

In arranger view, hold the horizontal encoder and press Play to switch from session clip looping back to the arrangement, starting at the left-most visible column (or hold a row pad to start from that position). The change happens at the end of the loop, in time with the sequence. With accessibility shortcuts enabled, hold Cross instead of the horizontal encoder.

# Change instrument preset

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + turn(SELECT)
```

Not for audio clips.

# Change clip type to synth

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(SYNTH)
```

# Change clip type to kit

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(KIT)
```

Only works on a track with no notes. Tracks with notes can't be changed to or from a kit.

# Change clip type to MIDI

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(MIDI)
```

# Change clip type to CV

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(CV)
```

# Add new instrument clip from arranger view (unused row)

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + turn(SELECT)
```

Uses a greyed-out button on an unused row.

# Add new synth clip type (unused row)

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(SYNTH)
```

# Add new MIDI clip type (unused row)

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(MIDI)
```

# Add new CV clip type (unused row)

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(CV)
```

# Delete instrument row from arranger

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(SAVE)
```

Only works when the track has no clips in Song view and no clip instances in the arrangement; otherwise a popup asks you to delete them first.

# Rename track

#OFFICIAL #ARRANGER

```shortcut
hold(AUDITION) + press(NAME)
```

In clip view you can also rename a synth, MIDI, CV or audio track with Shift + Name Pad, under EDIT NAME > EDIT TRACK NAME.

# Toggle Track Link

#COMMUNITY #ARRANGER

```shortcut
hold(AUDITION) + press(ENTIRE)
```

With track link enabled, parameter edits affect the entire track. Otherwise only the current clip is affected.

# Start playback from current scroll position (Alternative Playback)

#OFFICIAL #COMMUNITY #ARRANGER

```shortcut
press(PLAY)
```

Requires "Alternative Playback Start Behaviour" enabled. With playback off.

# Start Arranger playback from start (Alternative Playback)

#OFFICIAL #COMMUNITY #ARRANGER

```shortcut
hold(X) + press(PLAY)
```

Requires "Alternative Playback Start Behaviour" enabled. With playback off.

# Record tempo automation

#COMMUNITY #ARRANGER

```shortcut
press(RECORD), press(PLAY), turn(TEMPO)
```

While recording into the arrangement, tempo changes are recorded where they happen. Shift + Tempo removes all tempo automation.

# Show / set tempo at a clip instance

#COMMUNITY #ARRANGER

```shortcut
hold(GRID_LIT) + turn(TEMPO)
```

The first turn shows the tempo at the held pad's position. Turning again sets it from there up to the next tempo change. Not available while following an external clock.

# Toggle Arranger Auto-Scroll

#COMMUNITY #ARRANGER #AUTOMATION_PARAMETER

```shortcut
press(CROSS)
```

Toggles automatic scrolling during playback in Arranger View. While it's on, pressing Play in Arranger View starts from the current screen, and holding the horizontal encoder + Play starts from the beginning instead.
