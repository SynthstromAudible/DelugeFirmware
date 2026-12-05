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
| `AKitPassesALearnedCCToItsOwnKnobsAndItsDrums` | A kit offers a CC to its own knobs and to each row's drum |
| `AnAudioOutputPassesALearnedCCToItsKnobs` | An audio output's learned knob is turned |
| `EveryInstrumentsLearnedEditWaitsForASongWriteAndIsMadeOnce` | One CC learned to all four waits for a song's write, then moves each one step |
| `EveryInstrumentPassesLearnedPitchBendOn` | Learned pitch bend reaches a synth, a kit and an audio output, and waits for a write |
| `AKitPassesLearnedPitchBendToADrumsRow` | Learned pitch bend sets a drum's parameter in its row |
| `MidiFollowTurnsTheCurrentClipsParameter` | MIDI Follow reaches a synth, a kit's drum, a kit with affect-entire, and an audio output |
| `AMidiFollowFaderMovedAndReturnedDuringASongWriteEndsWhereItBegan` | Each waiting MIDI Follow message starts from where the last left the parameter |
| `EachMidiFollowTrackChannelTurnsOneOutput` | Each Track channel turns one output, no two the same |
| `ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown` | A learned knob turned while its clip is step-edited sets the region as a step, also with the automation editor shown and its interpolation on |
| `APatchCableRecreatedFromItsMenuHasThePolarityItShows` | The patch cable strength menu recreates a route it turned down to zero with the polarity it shows |
| `AGoldKnobCreatesARouteTheSoundLacksOnlyWhenTurned` | Naming a gold knob's route and drawing its indicator create nothing; turning it creates the route |
| `TheAutomationEditorCreatesARouteOnlyForAnEdit` | The automation editor looks a route up without creating it, and shows it at the value a turn edits |
| `ARecordingSynthsEditIsntMadeAgainForAKitWhichWaited` | An edit a recording clip took isn't repeated when the message is handled again for a kit |
| `AnInstrumentsOwnUseOfACCIsntRepeatedForAnEditWhichWaited` | A synth's use of the mod wheel on its own channel isn't repeated when the CC is handled again for a knob which waited |
| `MidiFollowsPassToTheInstrumentIsntRepeated` | Nor is MIDI Follow's pass of a CC to the current clip's instrument |
| `AMidiFollowTrackChannelsPassToTheInstrumentIsntRepeated` | Nor a Track channel's |
| `AMidiFollowTrackMuteIsntRepeatedForAnEditWhichWaited` | A Track channel's mute toggles its clip once |
| `AMidiFollowTrackSoloIsntRepeatedForAnEditWhichWaited` | A Track channel's solo is done once |
| `AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers` | A clip added to the arrangement during a song's write leaves the others' positions as they're written |

The five from `AnInstrumentsOwnUse...` to `...TrackSolo...` each cover one of the checks which stop a message kept
for a song's write from doing again what it did as it arrived (`Output::SongWrite::replaying()`): removing any one
fails its test and no other. Each has something move on before the write ends, so that a second handling would put
it back: another controller moves the wheel, or a toggle would undo itself.

## How it's built

On the firmware above its hardware, as the parameter tests are: see `../firmware/README.md`.

## What isn't covered

- No audio is rendered and no note is played. The tests send CCs and pitch bend only.
- MIDI and CV instruments, and MPE. A member channel's CC to an instrument goes through the same check as the mod
  wheel's test covers, but no test sends one.
- The MIDI engine before it hands a message over: running status, the cables' own handling, MIDI thru.
