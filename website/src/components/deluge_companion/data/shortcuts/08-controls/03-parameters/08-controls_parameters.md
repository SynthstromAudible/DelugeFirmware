capability: CONTROLS
capability-order: 9
sub-capability: Controls (Parameters)
sub-capability-order: 3

# Assign gold dial control of parameters - first select parameter

#OFFICIAL #SYNTH #KIT

```shortcut
hold(LEARN) + turn(PARAMETER)
```

More assignable options are available through the sound editor. Make sure the parameter itself, not just its category, is selected.

# Check gold dial control of parameters - first select parameter

#OFFICIAL #COMMUNITY #SYNTH #KIT

```shortcut
turn(PARAMETER)
```

Check the LCD screen for parameter variation when selected and adjusted.

```community
In the community firmware, turning a gold dial will display the name of the parameter it controls in addition to the current value on the OLED display.
```

# Select a parameter bank

#OFFICIAL

```shortcut
press(PARAMBUTTON)
```

Pressing the circular buttons between the gold dials will change the parameters that each gold dial controls.

# Check parameter assignment to gold dial

#COMMUNITY #ARRANGER #SESSION #SYNTH #KIT

```shortcut
hold(PARAMBUTTON)
```

```community
In the community firmware, pressing the circular buttons between the gold dials will display the parameters that each gold dial controls.
```

# Cycle parameter assignment to gold dial between LPF, HPF, and EQ

#OFFICIAL

```shortcut
press(MOD_CUTOFF), press(UPPER_PARAM)
```

Select Cutoff / Res parameter bank. Press upper gold dial to toggle between LPF, HPF and EQ.

# Change LPF or HPF mode depending on parameter assignment to gold dial

#OFFICIAL

```shortcut
press(MOD_CUTOFF), press(LOWER_PARAM)
```

Select Cutoff / Res parameter bank. Press lower gold dial when parameter bank is set to LPF or HPF to cycle between LPF or HPF modes.

# Edit the lower or upper parameter

#OFFICIAL

```shortcut
turn(PARAMETER)
```

Turn lower or upper gold dial to adjust the assigned parameter.

# Delete automation of recorded parameter

#OFFICIAL #SYNTH #KIT #MIDI

```shortcut
hold(SHIFT) + press(PARAMETER)
```

Deletes recorded automation for the selected parameter.

# Delete automation of tempo

#COMMUNITY #ARRANGER

```shortcut
hold(SHIFT) + press(TEMPO)
```

Deletes recorded automation for tempo in arranger view.

# Copy automation of parameter

#OFFICIAL #SYNTH #KIT

```shortcut
hold(LEARN) + press(PARAMETER)
```

Automation is copied one parameter at a time at the current zoom level. You can copy between parameters, clips, and songs.

# Paste automation of parameter

#OFFICIAL #SYNTH #KIT

```shortcut
hold(SHIFT) + hold(LEARN) + press(PARAMETER)
```

Pastes the copied automation onto the parameter of the pushed gold knob.

# Parameter change / lock per note in clip view

#OFFICIAL #COMMUNITY #CLIP #SYNTH #KIT

```shortcut
hold(GRID_LIT) + turn(PARAMETER)
```

Hold one or more note pads and turn a gold knob to set a parameter lock for just those notes (up to 8 per note). Notes with locks are drawn white. Parameters shared by the whole sound (e.g. reverb, delay, mod FX) can't be locked and get step automation instead.

# Delete parameter lock (Note Editor)

#COMMUNITY #MENU #MENU_NOTE #SYNTH #KIT

```shortcut
hold(SHIFT) + press(SAVE)
```

In the Note Editor's PARAM LOCKS page (hold the note, press Select, then Cross to reach the second page), highlight a lock and press Shift + Save to delete it. Choose CLEAR ALL to remove every lock on the note.

# Parameter change / lock per clip in session view or arranger view

#OFFICIAL #ARRANGER #SESSION

```shortcut
hold(GRID_LIT) + turn(PARAMETER)
```

Changes or locks the selected parameter per clip in Session View.

# FX Toggle Options - Upper Gold Knob

#OFFICIAL #SYNTH #KIT #ARRANGER #SESSION

```shortcut
press(UPPER_PARAM)
```

When the relevant parameter is selected, this toggles the upper FX option blocks such as LP/HP/EQ mode, Ping-Pong, compressor sync, effect type, or stutter mode.

# FX Toggle Options - Lower Gold Knob

#OFFICIAL #SYNTH #KIT #ARRANGER #SESSION

```shortcut
press(LOWER_PARAM)
```

When the relevant parameter is selected, this toggles the paired lower FX option blocks such as slope type, delay style, room size, effect depth/offset/feedback, or stutter ramp speed.

# Delay sync type and rate on gold knobs

#COMMUNITY #SYNTH #KIT #ARRANGER #SESSION

```shortcut
press(MOD_DELAY_TIME), press(UPPER_PARAM), press(LOWER_PARAM)
```

With SETTINGS > COMMUNITY FEATURES > ALTERNATIVE GOLDEN KNOB DELAY PARAMS on and the Delay mod button selected, pressing the upper gold knob steps the delay sync type and pressing the lower gold knob steps the sync rate, instead of ping-pong and analog. Holding the Delay mod button shows the current sync type and rate.

# Kit-level parameters on gold knobs

#OFFICIAL #KIT

```shortcut
press(ENTIRE), turn(PARAMETER)
```

With Affect Entire on in a kit clip, the gold knobs change the whole kit's parameters instead of the selected row's.

# Momentary stutter

#OFFICIAL

```shortcut
press(MOD_STUTTER), hold(UPPER_PARAM)
```

Select stutter parameter bank and hold down upper gold dial to engage stutter.

# Momentary stutter and adjust stutter rate

#OFFICIAL

```shortcut
press(MOD_STUTTER), hold(UPPER_PARAM) + turn(UPPER_PARAM)
```

Select stutter parameter bank and hold down upper gold dial to engage stutter. Turn upper gold dial while stutter is engaged to change stutter rate at same time as stutter.

# Delete Parameter Automation from Sound Editor Menu

#OFFICIAL #MENU #MENU_SOUND

```shortcut
hold(SHIFT) + press(SELECT)
```

While in the sound editor menu for an automatable parameter, hold shift and press select to delete automation for the selected parameter.
