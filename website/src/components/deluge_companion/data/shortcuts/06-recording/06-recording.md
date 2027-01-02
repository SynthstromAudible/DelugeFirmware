capability: RECORDING
capability-order: 7
sub-capability: Recording (Global)
sub-capability-order: 1

# Record to arranger - live record parameter changes and MIDI notes (RECORD to end)

#OFFICIAL #SESSION

```shortcut
hold(RECORD) + press(SONG)
```

Both Record and Song buttons flash while active. Play or Song stops recording. While this mode is active you cannot change to Clip or Arranger mode.

Live recording can capture parameter changes, MIDI notes, and parameter changes on existing MIDI-learned clips.

# Append recording to existing arrangement (from arrangement mode; RECORD to end)

#OFFICIAL #ARRANGER

```shortcut
turn(X), press(SONG), hold(RECORD) + press(SONG)
```

Move the play bar to the point where you want to append new live recording to the arranger. Everything to the right of the play bar is deleted and the new recording is appended. You can undo if a mistake is made.

# Toggle record arm

#OFFICIAL #SESSION

```shortcut
hold(RECORD) + press(LAUNCH)
```

Hold Record to see every clip's record arming on its launch pad (flashing = armed). Pressing a clip's launch pad cycles it through: not armed, armed (overdubs record into the same clip), and for audio clips armed with overdubs recorded into a new clip (magenta).

# Toggle record arm (arranger)

#OFFICIAL #ARRANGER

```shortcut
hold(RECORD) + press(LAUNCH)
```

Arms or disarms the track for recording. Armed tracks' mute pads flash red while Record is held.

# Start loop record

#OFFICIAL #SESSION

```shortcut
press(RECORD), press(PLAY)
```

# Create and record clip (grid layout)

#COMMUNITY #SESSION #SESSION_GRID

```shortcut
press(PLAY), press(RECORD), press(GRID_UNLIT)
```

In green (launch) mode, with playback running and Record on, pressing an empty pad creates a clip there and arms it to record. Needs Settings > Defaults > UI > Song > Grid > Empty Pads > Create + Record.

# Close loop recording - on recording clip row

#OFFICIAL #SESSION

```shortcut
press(LAUNCH)
```

# Close loop recording and immediately play in solo

#OFFICIAL #SESSION

```shortcut
hold(X) + press(LAUNCH)
```

# Record loop during playback

#OFFICIAL #SESSION

```shortcut
press(RECORD), press(PLAY), press(LAUNCH)
```

# Record overdub - press grid directly underneath existing audio clip

#OFFICIAL #SESSION

```shortcut
press(RECORD), press(PLAY), hold(RECORD) + press(GRID)
```

# Record overdub - with continuous layering - press grid directly underneath existing audio clip

#OFFICIAL #SESSION

```shortcut
press(RECORD), press(PLAY), hold(RECORD) + press(AUDITION)
```

Continuous overdubbing starts at the next loop restart (the launch pad flashes green). Press the launch pad once to keep overdubbing without layering, or twice to stop recording.

# Choose source clip for LOOP / LAYERING LOOP command

#OFFICIAL #SESSION

```shortcut
hold(GRID_LIT) + press(EXTERNAL)
```

Hold a clip's pad and send the learned LOOP or LAYERING LOOP MIDI command. The overdub is made from the held clip instead of the current clip.

# Tempo detection for loop pedal recording - start with a blank song

#OFFICIAL #SESSION

```shortcut
press(RECORD), press(PLAY)
```

In a blank song with the metronome off, start recording a loop; its length sets the tempo. Tempo detection is disabled while the metronome is on (Shift + Tap Tempo toggles the metronome).

# Preset tempo for loop recording

#OFFICIAL #SESSION

```shortcut
press(GRID_UNLIT), press(KIT), turn(TEMPO)
```

# Enable count-in before recording

#OFFICIAL #ARRANGER #SESSION #CLIP

```shortcut
hold(SHIFT) + press(SELECT), turn(SELECT) + press(SELECT), menu(COUNT_IN)
```

Sets a count-in of 1 to 4 bars (or OFF) that plays when you press Play with Record on. It applies to any recording, including notes in clip view, but not to tempoless recording.

# Change threshold recording mode

#COMMUNITY #ARRANGER #SESSION #CLIP

```shortcut
hold(RECORD) + turn(SELECT)
```

The first turn shows the song's threshold recording mode; turning again changes it (OFF, LOW, MEDIUM, HIGH). With a threshold set, audio recording waits until the input passes it.

# Grid View Loop Pads

#COMMUNITY #SESSION #SESSION_GRID

```shortcut
press(AUDITION)
```

Enables the Loop and Layering Loop grid sidebar pads so you can trigger LOOP and LAYERING LOOP without a MIDI controller. Hold Shift and they turn orange and cyan and trigger LOOP TAKE and LAYERING LOOP TAKE.
