# Instrument tests

`InstrumentTests` runs MIDI input through the firmware's own instruments: a synth (`SoundInstrument`), a kit with
a sound drum (`Kit`, `SoundDrum`), and an audio output (`AudioOutput`), each with its real clip, in a real `Song`.
A test's CC or pitch bend enters where the MIDI engine hands it to the firmware, at
`PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`, and everything from there to the parameter is the
firmware's code.

They cover how each instrument passes a message on, and MIDI Follow's way to a parameter through
`Output::getModelStackWithParam()`.

| Test | Shows |
| --- | --- |
| `ASynthPassesALearnedCCToItsSound` | A synth's learned knob is turned through `SoundInstrument` |
| `APatchCableRecreatedFromItsMenuHasThePolarityItShows` | The patch cable strength menu recreates a route it turned down to zero with the polarity it shows |
| `AKitPassesALearnedCCToItsOwnKnobsAndItsDrums` | A kit offers a CC to its own knobs and to each row's drum |
| `TheAutomationEditorsRightEncoderLeavesAClipAloneOnTwoPadsPastItsEnd` | The right encoder on two pads past the clip's end writes nothing, not the clip's last step |
| `AnAudioOutputPassesALearnedCCToItsKnobs` | An audio output's learned knob is turned |
| `ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown` | A learned knob turned while its clip is step-edited sets the region as a step, also with the automation editor shown and its interpolation on |
| `EveryInstrumentPassesLearnedPitchBendOn` | Learned pitch bend reaches a synth, a kit and an audio output |
| `AKitPassesLearnedPitchBendToADrumsRow` | Learned pitch bend sets a drum's parameter in its row |
| `MidiFollowTurnsTheCurrentClipsParameter` | MIDI Follow reaches a synth, a kit's drum, a kit with affect-entire, and an audio output |
| `MidiFollowRecordsArrangementAutomationIntoTheTake` | A CC MIDI Follow sends during arrangement recording records into the take, not the session clip |
| `EachMidiFollowTrackChannelTurnsOneOutput` | Each Track channel turns one output, no two the same |
| `AHorizontalMenuLeavesARefusedCableEditsErrorShowing` | Turning Vibrato on a synth with every cable slot used and without that route shows too many patch cables, which the Master menu leaves showing rather than replacing it with a notification; with a free slot, the edit is made and notified |

## How it's built

On the firmware above its hardware, as the parameter tests are: see `../firmware/README.md`.

## What isn't covered

- No audio is rendered and no note is played. The tests send CCs and pitch bend only.
- MIDI and CV instruments, and MPE. A member channel's CC to an instrument goes through the same check as the mod
  wheel's test covers, but no test sends one.
- The MIDI engine before it hands a message over: running status, the cables' own handling, MIDI thru.
