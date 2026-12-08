capability: SYSTEM
capability-order: 1
sub-capability: System (Controls)
sub-capability-order: 2
sub-sub-capability: System (MIDI)
sub-sub-capability-order: 3

# Enter MIDI learn mode

#OFFICIAL

```shortcut
hold(LEARN)
```

# External controller to play synth or kit

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(LEARN) + hold(AUDITION) + press(EXTERNAL)
```

In Synth, any audition / row pressed assigns all. In Kit, only the pressed instrument / row is learned. Deluge learns incoming MIDI note data and maps it to the clip.

# External controller to trigger clip (from song mode)

#OFFICIAL #SESSION

```shortcut
hold(LEARN) + hold(LAUNCH) + press(EXTERNAL)
```

Hold Learn and a clip's launch (mute) pad in Song view, then send a MIDI note from the external controller. That note then toggles the clip's mute. Deluge uses MIDI notes, not CC values, for mapping.

# External controller to trigger play (from song mode)

#OFFICIAL #SESSION

```shortcut
hold(LEARN) + hold(PLAY) + press(EXTERNAL)
```

Can trigger Play from Song mode via an external MIDI controller. Deluge uses MIDI notes, not CC values, for mapping.

# External controller to trigger record (from song mode)

#OFFICIAL #SESSION

```shortcut
hold(LEARN) + hold(RECORD) + press(EXTERNAL)
```

Can trigger Record from Song mode via an external MIDI controller. Deluge uses MIDI notes, not CC values, for mapping.

# Unlearn external controller to play synth or kit

#OFFICIAL #SYNTH #KIT #MIDI #CV

```shortcut
hold(LEARN) + press(AUDITION)
```

Hold Learn and press the audition pad without sending any MIDI to clear its learned input. Any already learned MIDI functions flash when the Learn/Input button alone is held.

# Unlearn external controller to trigger clip (from song mode)

#OFFICIAL #SESSION

```shortcut
hold(LEARN) + press(LAUNCH)
```

Hold Learn and press the clip's launch (mute) pad without sending any MIDI to clear its learned note.

# Unlearn external controller to trigger play (from song mode)

#OFFICIAL #SESSION

```shortcut
hold(LEARN) + press(PLAY)
```

Hold Learn and press Play without sending any MIDI to clear its learned note.

# Unlearn external controller to trigger record (from song mode)

#OFFICIAL #SESSION

```shortcut
hold(LEARN) + press(RECORD)
```

Hold Learn and press Record without sending any MIDI to clear its learned note.

# External control of parameter - first select parameter

#OFFICIAL #SYNTH #KIT

```shortcut
hold(LEARN) + press(EXTERNAL)
```

Learns external control of the selected Deluge parameter.

# Unlearn external control of parameter - first select parameter

#OFFICIAL #SYNTH #KIT

```shortcut
hold(SHIFT) + press(LEARN)
```

With the parameter's menu open, hold Shift and press Learn to clear its learned MIDI control.

# Mute by external MIDI for individual kit rows - in kit mode

#OFFICIAL #KIT

```shortcut
hold(LEARN) + hold(LAUNCH) + press(EXTERNAL)
```

Learns an external MIDI note to mute individual kit instruments / rows.

# MIDI Follow Unlearn

#COMMUNITY #MIDI

```shortcut
hold(SHIFT) + press(LEARN)
```

Unlearns a MIDI Follow channel or device from the current MIDI Follow submenu.

# Learn global MIDI command (e.g. LOOP, LAYERING LOOP, RESTART)

#OFFICIAL #COMMUNITY #MENU #MENU_SETTINGS

```shortcut
hold(SHIFT) + press(SELECT), turn(SELECT), press(SELECT), hold(LEARN) + press(EXTERNAL)
```

Open SETTINGS > MIDI > LEARN > COMMANDS, scroll to a command, then hold Learn and send the MIDI note / CC (for example from a footswitch). Turning Select or pressing Shift + Learn on the command clears it.
