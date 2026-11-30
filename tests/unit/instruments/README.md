# Instrument tests

`InstrumentTests` runs MIDI input through the firmware's own instruments: a synth (`SoundInstrument`), a kit with
a sound drum (`Kit`, `SoundDrum`), and an audio output (`AudioOutput`), each with its real clip, in a real `Song`.
A test's CC or pitch bend enters where the MIDI engine hands it to the firmware, at
`PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`, and everything from there to the parameter is the
firmware's code.

The parameter tests (`../parameters`) send the same input to a synth, for what it does to the parameters. These
cover how each instrument passes a message on, and MIDI Follow's way to a parameter through
`Output::getModelStackWithParam()`.

| Test | Shows |
| --- | --- |
| `ASynthPassesALearnedCCToItsSound` | A synth's learned knob is turned through `SoundInstrument` |
| `APatchCableRecreatedFromItsMenuHasThePolarityItShows` | The patch cable strength menu recreates a route it turned down to zero with the polarity it shows |
| `AKitPassesALearnedCCToItsOwnKnobsAndItsDrums` | A kit offers a CC to its own knobs and to each row's drum |
| `TheAutomationEditorsRightEncoderLeavesAClipAloneOnTwoPadsPastItsEnd` | The right encoder on two pads past the clip's end writes nothing, not the clip's last step |
| `AnAudioOutputPassesALearnedCCToItsKnobs` | An audio output's learned knob is turned |
| `ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown` | A learned knob turned while its clip is step-edited sets the region as a step, also with the automation editor shown and its interpolation on |
| `EveryInstrumentsLearnedEditWaitsForASongWriteAndIsMadeOnce` | One CC learned to all four waits for a song's write, then moves each one step |
| `EveryInstrumentPassesLearnedPitchBendOn` | Learned pitch bend reaches a synth, a kit and an audio output, and waits for a write |
| `AKitPassesLearnedPitchBendToADrumsRow` | Learned pitch bend sets a drum's parameter in its row |
| `MidiFollowTurnsTheCurrentClipsParameter` | MIDI Follow reaches a synth, a kit's drum, a kit with affect-entire, and an audio output |
| `MidiFollowRecordsArrangementAutomationIntoTheTake` | A CC MIDI Follow sends during arrangement recording records into the take, not the session clip |
| `AMidiFollowFaderMovedAndReturnedDuringASongWriteEndsWhereItBegan` | Each waiting MIDI Follow message starts from where the last left the parameter |
| `EachMidiFollowTrackChannelTurnsOneOutput` | Each Track channel turns one output, no two the same |
| `AHorizontalMenuLeavesARefusedCableEditsErrorShowing` | Turning Vibrato on a synth with every cable slot used and without that route shows too many patch cables, with Track Link off or on, which the Master menu leaves showing rather than replacing it with a notification; with a free slot, the edit is made and notified |
| `AGoldKnobCreatesARouteTheSoundLacksOnlyWhenTurned` | Naming a gold knob's route and drawing its indicator create nothing; turning it creates the route |
| `TheAutomationEditorCreatesARouteOnlyForAnEdit` | The automation editor looks a route up without creating it, and shows it at the value a turn edits |
| `PerformanceViewsSelectEncoderStepsAnAutomatedEffectOnEachDetent` | Performance view's Select encoder turns on from the value it set, a step a detent |
| `TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites` | The automation editor's encoder creates no route on a pad past the clip's end, and creates it on a pad in the clip |
| `ALearnedKnobCreatesARouteOnlyOnceItPicksItsValueUp` | A learned knob creates no route until MIDI takeover's pickup lets it move the value |
| `SelectingAPadOfARouteTheClipLacksAuditionsTheClipsOtherAutomation` | Selecting a pad auditions the clip's other automation though the selected route doesn't exist |
| `RedoingALearnedKnobsNewRouteRestoresItsPolarity` | Redoing a learned knob's edit which created a route recreates it with its polarity |
| `ARecordingSynthsEditIsntMadeAgainForAKitWhichWaited` | An edit a recording clip took isn't repeated when the message is handled again for a kit |
| `AKnobTurnedAsACountInEndsDuringASongWriteIsMadeOnce` | A knob turned as a count-in ends during a song's write is edited once, as it would have been as it arrived |
| `ATempoKnobTurnedAsACountInEndsDuringASongWriteRecordsNothing` | The song's tempo, edited as live input, records nothing when a knob which waited is handled after a count-in ends |
| `AClipDisarmedDuringASongWriteIsntEditedAgain` | A clip which recorded a CC isn't edited again by it, though disarmed by the time it's handled for a kit |
| `AMidiFollowEchoIgnoredDuringASongWriteIsntTakenForAnEditLater` | A CC MIDI Follow ignored as its feedback's echo stays ignored once the echo's second has passed |
| `AnEditWaitingForAClipIsMadeBeforeTheClipRecordsDuringASongWrite` | A count-in edit held by a song's write is made before the clip records, so the recording plays back as without a save |
| `AnArrangementTakesFirstEditIsntMadeAgainForAKitWhichWaited` | A take's first recorded edit isn't made again when the message is handled for a kit |
| `AnInstrumentsOwnUseOfACCIsntRepeatedForAnEditWhichWaited` | A synth's use of the mod wheel on its own channel isn't repeated when the CC is handled again for a knob which waited |
| `MidiFollowsPassToTheInstrumentIsntRepeated` | Nor is MIDI Follow's pass of a CC to the current clip's instrument |
| `AMidiFollowTrackChannelsPassToTheInstrumentIsntRepeated` | Nor a Track channel's |
| `AMidiFollowTrackMuteIsntRepeatedForAnEditWhichWaited` | A Track channel's mute toggles its clip once |
| `AMidiFollowTrackSoloIsntRepeatedForAnEditWhichWaited` | A Track channel's solo is done once |
| `AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers` | A clip added to the arrangement during a song's write leaves the others' positions as they're written |
| `ANewInstrumentsParametersAreBoundToItsBaselines` | A new synth's, kit's, drum's and audio output's parameters are bound to their owner's baselines |
| `ADeletedKitRowsDrumGetsItsParametersBack` | A kit row is deleted; a row given the drum again gets its parameters back from the song's backups |
| `ARowInAnotherClipIsBoundToTheSameDrum` | A second kit clip's row for the same drum is bound to it, and with Track Link follows its knob |
| `AClipMadeForAnInstrumentTakesTheParametersADeletedClipLeft` | A clip is deleted from the song view; a new clip of the synth takes what it left |
| `AnInstrumentIsReplacedInASongWhichGoesOn` | A new synth replaces the song's; the track keeps its learned knob and its Track Link |

The five from `AnInstrumentsOwnUse...` to `...TrackSolo...` each cover one of the checks which stop a message kept
for a song's write from doing again what it did as it arrived (`Output::SongWrite::replaying()`): removing any one
fails its test and no other. Each has something move on before the write ends, so that a second handling would put
it back: another controller moves the wheel, or a toggle would undo itself.

## How it's built

On the firmware above its hardware, as the parameter tests are: see `../firmware/README.md`.

## What isn't covered

- Deleting an instrument's last clip, which removes the instrument from the song or puts it away (hibernation),
  and bringing one back. The tests delete a kit row, a second clip, and replace a synth.
- Three of the calls which bind parameters to their owner's baselines can't be told apart by these tests: in
  `Song::backUpParamManager()`, in `Clip::solicitParamManager()` where it finds a backup, and in
  `NoteRow::setDrum()`. Removing any one changes no result here, as the parameters arrive bound already: a binding
  survives being moved to the backups and being cloned. Each would matter for parameters which arrive from another
  owner, which no test here makes.
- No audio is rendered and no note is played. The tests send CCs and pitch bend only.
- MIDI and CV instruments, and MPE. A member channel's CC to an instrument goes through the same check as the mod
  wheel's test covers, but no test sends one.
- The MIDI engine before it hands a message over: running status, the cables' own handling, MIDI thru.
