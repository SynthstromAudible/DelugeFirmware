# Instrument tests

`InstrumentTests` runs MIDI input through the firmware's own instruments: a synth (`SoundInstrument`), a kit with
a sound drum (`Kit`, `SoundDrum`), and an audio output (`AudioOutput`), each with its real clip, in a real `Song`.
A test's CC or pitch bend enters where the MIDI engine hands it to the firmware, at
`PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`, and everything from there to the parameter is the
firmware's code.

The parameter tests (`../parameters`) send the same input to a synth, for what it does to the parameters. The
instrument tests, by file:

| File | Covers |
| --- | --- |
| `instrument_input_tests.cpp` | How each instrument passes a message on, and MIDI Follow's way to a parameter through `Output::getModelStackWithParam()` |
| `knob_value_tests.cpp`, `song_round_trip_tests.cpp` | The values a parameter of each kind takes from the firmware's own controls and files, and the automation view's selection a song keeps: an old song's, numbered before a move of parameters, loads as the parameter it was saved on |
| `automation_region_tests.cpp` | Automation written over a region of a clip, as the automation editor writes a pad's |
| `automation_view_tests.cpp` | The automation view as its documentation describes it |
| `note_recording_tests.cpp` | Notes recorded from the clip view's audition pads, MIDI input and the keyboard view during playback (forward, in reverse and ping-pong), notes played over the notes a row plays, and doubling the clip they're in |
| `oled_popup_tests.cpp` | The OLED's popup through a load's loading animation |
| `warble_load_tests.cpp` | The version a warble LFO saves with, which warbles a file marks as saved before it, and the scaling of an old warble's cable depths |
| `mod_fx_level_tests.cpp` | How loud each wet mod FX plays, the version a warble or dimension saves with, and the volume of an old one made up for on load: in the sound, its clips and presets, kits, audio tracks and the song; and of a song, a synth and a kit c1.3.0 saved itself (`old_files/`) |
| `arp_note_off_tests.cpp` | The arpeggiator switching off every note it switched on: bass steps and the as-played note mode releasing the note playing before the last, and a kit row deleted below a held one |
| `arp_freeze_tests.cpp` | The arp freeze: freezing a clip's arpeggiator into its notes from the arp pattern menu's FREEZE, what it writes, what it refuses, and undo and redo |
| `arp_param_tests.cpp` | The arp's parameters reached each way the firmware reaches them: MIDI Follow's CCs and its feedback, the arp's menus, knobs learned from them, automation and the song file; and the notes the arp plays with them |
| `midi_follow_tests.cpp` | MIDI Follow's mapping file, written to a card and read back, and its default mappings |
| `sound_editor_setup_tests.cpp` | The sound editor opened on a menu item for a sound, as a shortcut opens it: the item shown or refused by the sound it's opened for |
| `heard_notes.h` | Notes heard as they play: a clip played and rendered as the audio routine plays and renders it, each note a sound plays heard as a voice starting and releasing |
| `menu_hierarchy_tests.cpp` | The menus the sound editor shows in each context, which the website's menu hierarchies page is checked against (`website/scripts/verify-menu-hierarchies.mjs`) |
| `param_collection_tests.cpp` | Every parameter collection of each kind of clip reached by each operation which goes through them all |
| `preset_file_tests.cpp` | Presets saved to a card and loaded back from it, and a clip changed to a synth taking a preset from the card |

The routing tests check which parameter a message reaches. They don't check the value it renders at: that's what the
value tests are for.

The automation editor's tests check a value they change everywhere the editor shows it: each pad of the grid, the
display and the gold knobs' indicators (`misrendered()`, in `automation_editor.h`), so none can show another value
unnoticed.

| Test | Shows |
| --- | --- |
| `ASynthPassesALearnedCCToItsSound` | A synth's learned knob is turned through `SoundInstrument` |
| `APatchCableRecreatedFromItsMenuHasThePolarityItShows` | The patch cable strength menu recreates a route it turned down to zero with the polarity it shows |
| `AKitPassesALearnedCCToItsOwnKnobsAndItsDrums` | A kit offers a CC to its own knobs and to each row's drum |
| `APadPastAClipsEndPressedWhileOneInItIsHeldIsIgnored` | In the automation editor, a pad past the clip's end pressed while a pad in it is held is ignored: no two-pad selection, and the encoder turns the held pad |
| `APadInAClipPressedWhileOnePastItsEndIsHeldIsSelectedAlone` | A pad in the clip pressed while one past its end is held is selected alone, and the encoder turns it |
| `TheAutomationEditorsRightEncoderLeavesAClipAloneOnAPadPastItsEnd` | The right encoder on two pads selected, the right of which the clip has since been shortened past, writes nothing, not the clip's last step |
| `APadPastAClipsEndPressedInPadSelectionModeIsIgnored` | A pad past the clip's end pressed in pad selection mode is ignored: the pad or two pads selected stay selected, and the gold knobs turn them |
| `ShorteningAClipShowsTheLeftOfTwoSelectedPadsAlone` | In pad selection mode, shortening the clip with two pads selected leaves the left one selected alone, and the display and both knob indicators show its value |
| `AHorizontalTurnWhileTwoPadsAreHeldKeepsThemSelected` | Two pads held stay selected through a turn of the horizontal encoder, which with pads held moves nothing |
| `ATurnThatScrollsNothingKeepsTwoSelectedPads` | A turn of the horizontal encoder that scrolls nothing leaves two pads selected in pad selection mode as they were |
| `ScrollingShowsTheStepUnderTheSelectedPad` | A scroll to another page shows the value of the step now under the selected pad, on the display and both knob indicators |
| `APadOfTwoSelectedTappedShowsItsValueAsOneSelectedAlone` | A pad of two selected, tapped, is selected alone and shows its value at its step's middle, as a pad selected alone does, not at its edge |
| `TurningOneEndOfTwoSelectedPadsLeavesTheOther` | Turning one end of two pads selected, however far, leaves the other end's value as it was |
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
| `OneWriteSetsARegionWhoseEndNodeMovesTheNodes` | One write sets a region whose first pad has a node and whose end doesn't, inserting the end's node, also when that moves the nodes (#4615), so the automation editor writes each pad's region once |
| `AKnobTurnedOnANoteOfARowLongerThanItsClipAutomatesTheWholeClip` | A gold knob turned on a note held on a row longer than its clip, zoomed out until the note is the row's whole length, automates the whole clip, leaving its clip value as it was, and leaves the nodes in order (E433) |
| `AHeldNotesKnobAutomatesJustTheNote` | A gold knob turned on a held note, alone in its row, for a synth's parameter a note can't lock (the delay's), automates it over just the note, from its start to its end, rather than setting it for the whole clip |
| `AHeldNotesKnobAutomatesJustTheNoteOfAKitWithAffectEntire` | The same for a kit's own parameter with AFFECT ENTIRE on |
| `AHeldNotesLearnedKnobAutomatesJustTheNote` | The same for a MIDI-learned knob |
| `AHeldNotesKnobAutomatesJustTheNoteOfAMidiClip` | The same for a MIDI clip's CC |
| `AHeldNotesKnobLeavesTheStepsUpToTheNextNote` | The same with a later note in the row: the steps up to it are left as they were |
| `AHeldNotesKnobAutomatesANoteShorterThanItsStep` | A note shorter than its pad's step, starting after the step's start, is automated from its start to its end, not over the step |
| `AHeldBlurredSquaresKnobAutomatesFromItsFirstNoteToItsLastNotesEnd` | A pad showing several notes (a blurred square) is automated from the leftmost note's start to the rightmost note's end |
| `AHeldNotesKnobAutomatesTheNoteItLengthened` | A held note lengthened by pressing a later pad in its row is automated over its new length |
| `AHeldNotesKnobAutomatesTheNoteItNudged` | A held note nudged a tick later is automated where it's moved to |
| `AHeldBlurredSquaresKnobAutomatesItsNotesAfterItsFirstIsNudgedOutOfIt` | A blurred square's first note nudged a tick earlier, out of the square: the knob automates from the nudged note's new start to the rightmost note's end |
| `AHeldBlurredSquaresKnobAutomatesItsNotesAfterANudgeMovesNone` | A blurred square nudged with no note at its start, so none moves: the knob still automates from the leftmost note's start to the rightmost note's end |
| `AHeldNotesKnobAutomatesANoteWrappingRoundTheLoop` | A held note running past the loop's end, round to its start, is automated over all of it, round to the loop's start too |
| `AHeldNotesKnobStopsAtTheEndOfAClipShorterThanItsRow` | A held note on a row longer than its clip, running past the clip's end, is automated up to the clip's end and not round to its start |
| `AHeldNotesKnobAutomatesANoteAsLongAsTheClip` | A held note as long as the clip is automated over the whole clip, its clip value left as it was, rather than the knob setting the clip value |
| `AHeldNotesKnobAutomatesANoteAsLongAsTheClipFromALaterStep` | The same for such a note from a later step, running round the loop's end |
| `ExpressionRecordedOnAHeldNoteAsLongAsTheClipIsAutomated` | Expression recorded on a held note as long as the clip automates the row's expression over the whole loop |
| `ANotePlacedAloneInItsRowClearsItsExpression` | A note placed alone in a kit's row clears the row's expression, leaving it unautomated rather than automated at 0 |
| `AHeldNotesKnobKeepsTheRampsBesideTheNote` | A held note's knob turned in automation ramping across the note leaves the ramps either side as they were, as the automation view's pad does |
| `AnErrorShownBeforeTheLoadingAnimationStaysShowing` | An error the OLED shows just before a load, e.g. too many patch cables as a preset is read, stays showing through the load's loading animation, as on the seven-segment display; with nothing showing, the animation shows and goes |
| `AGoldKnobCreatesARouteTheSoundLacksOnlyWhenTurned` | Naming a gold knob's route and drawing its indicator create nothing; turning it creates the route |
| `TheAutomationEditorCreatesARouteOnlyForAnEdit` | The automation editor looks a route up without creating it, and shows it at the value a turn edits |
| `PerformanceViewsSelectEncoderStepsAnAutomatedEffectOnEachDetent` | Performance view's Select encoder turns on from the value it set, a step a detent |
| `TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites` | The automation editor's encoder creates no route on a pad past the clip's end, and creates it on a pad in the clip |
| `ALearnedKnobCreatesARouteOnlyOnceItPicksItsValueUp` | A learned knob creates no route until MIDI takeover's pickup lets it move the value |
| `SelectingAPadOfARouteTheClipLacksAuditionsTheClipsOtherAutomation` | Selecting a pad auditions the clip's other automation though the selected route doesn't exist |
| `RedoingALearnedKnobsNewRouteRestoresItsPolarity` | Redoing a learned knob's edit which created a route recreates it with its polarity |
| `ADrumsStutterRateTurnIsUndoneAndRedone` | A drum's stutter rate turned on its gold knob in the clip view is undone and redone, as in the automation editor, without freezing (E369) |
| `StutterRateTurnedWhileRecordingIsAutomated` | Stutter rate turned on its gold knob in the clip view while the clip records is recorded as automation, as any parameter is |
| `ARecordingSynthsEditIsntMadeAgainForAKitWhichWaited` | An edit a recording clip took isn't repeated when the message is handled again for a kit |
| `AKnobTurnedAsACountInEndsDuringASongWriteIsMadeOnce` | A knob turned as a count-in ends during a song's write is edited once, as it would have been as it arrived |
| `ATempoKnobTurnedAsACountInEndsDuringASongWriteRecordsNothing` | The song's tempo, edited as live input, records nothing when a knob which waited is handled after a count-in ends |
| `AClipDisarmedDuringASongWriteIsntEditedAgain` | A clip which recorded a CC isn't edited again by it, though disarmed by the time it's handled for a kit |
| `AMidiFollowEchoIgnoredDuringASongWriteIsntTakenForAnEditLater` | A CC MIDI Follow ignored as its feedback's echo stays ignored once the echo's second has passed |
| `AnEditWaitingForAClipIsMadeBeforeTheClipRecordsDuringASongWrite` | A count-in edit held by a song's write is made before the clip records, so the recording plays back as without a save |
| `KnobsTurnedDuringACountInAsASongSavesAreTheSameWithTrackLinkOffAndOn` | Knobs on ten parameters of a synth, a kit and an audio output, turned during a count-in and as their clips record while a song saves, play the same as without the save with Track Link off and on; the song saved holds the baselines and the clips which didn't record as the save began, and each recorded curve as it plays |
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
| `EachContextsMenusAreWalkedAsTheFirmwareShowsThem` | Each context's menus walk, with each selection set to each value, without reaching unbuilt firmware; with `DELUGE_MENU_HIERARCHY_DUMP` set, written there for the website's check |
| `ADrumsMenuOpenedAfterAffectEntireIsTurnedOffEditsTheDrum` | A drum's menu, opened with select after AFFECT ENTIRE is turned off, edits the drum, and its master menu opens without freezing (E411) |
| `ADrumsMenuOpenedInTheAutomationEditorAfterAffectEntireIsTurnedOffEditsTheDrum` | The same, with select pressed in the automation editor |

The five from `AnInstrumentsOwnUse...` to `...TrackSolo...` each cover one of the checks which stop a message kept
for a song's write from doing again what it did as it arrived (`Output::SongWrite::replaying()`): removing any one
fails its test and no other. Each has something move on before the write ends, so that a second handling would put
it back: another controller moves the wheel, or a toggle would undo itself.

## The automation view

The automation view's tests drive it through its pads, buttons and encoders, as its documentation describes
(`website/src/content/docs/features/automation_view.mdx`), on a synth's parameters and routes, a kit's row and the kit,
a MIDI clip's CC and the arrangement.

| Test | Shows |
| --- | --- |
| `AParameterWithoutAutomationShowsDimly` | A parameter without automation shows its value on every step, dimly, and "not automated" |
| `APadSetsItsStepToItsRowsValue` | A pad sets its step to its row's value, from 0 to 128, which the display shows as the menu does, and automates the parameter |
| `APadWhoseStepIsTheWholeClipAutomatesIt` | A pad whose step is a one-step clip's whole length automates the parameter, leaving its clip value as it was |
| `TwoPadsInAColumnSetItsStepBetweenThem` | Two pads in one column set its step to the middle of their rows' ranges |
| `ARoutesPadsRunFromMinusFiftyToFifty` | A route's pads run from -50 to 50, and its two middle pads together set it to 0 |
| `ALongPressRampsSmoothlyWithInterpolation` | A long press ramps from its first pad to its second, smoothly through each step with interpolation on |
| `ALongPressStepsWithoutInterpolation` | Shift and the interpolation pad turn interpolation off, and a long press then ramps in steps |
| `AGoldKnobTurnsAHeldPadsStep` | A gold knob turned while a pad is held turns that pad's step, and no other |
| `ALongPressesGoldKnobsTurnItsEnds` | The gold knobs turn a long press's start and end, re-ramping between them |
| `AGoldKnobTurnsEveryStepOfAParameterWithoutAutomation` | A gold knob turned with no pad held turns every step of a parameter without automation, leaving it without |
| `PadSelectionModesShortcutEntersAndLeavesIt` | Shift and the pad selection pad enter pad selection mode, the cursor on the first pad, and leave it |
| `APadInPadSelectionModeSelectsItsStep` | In pad selection mode a pad selects its step rather than setting it, and the gold knobs turn it |
| `ALongPressInPadSelectionModeSelectsTwoPads` | In pad selection mode a long press selects two pads, each knob's indicator showing one; a pad between them held shows its value, and a pad tapped is selected alone |
| `ShiftingMovesOnlyTheShownParametersAutomation` | The vertical encoder held and the horizontal turned shift the shown parameter's automation a step, wrapping round, and no other's |
| `LearnAndAGoldKnobsPressCopyAndPasteAutomation` | Learn and a gold knob's press copy automation, and with shift paste it onto another parameter; the overview shows both automated |
| `LearnAndTheHorizontalEncodersPressCopyAndPasteAutomation` | Learn and the horizontal encoder's press copy and paste automation too |
| `TheSongsAutomationPastedAtTheStartMovesWithTimeInsertedInTheArranger` | The song's automation pasted at the arrangement's start, over another value, keeps its nodes within the longest arrangement, so time inserted at the start in the arranger moves all of it a step later |
| `ShiftAndAGoldKnobsPressDeleteAutomation` | Shift and a gold knob's press delete automation, leaving the last pad's value |
| `TheHorizontalEncoderAndBackDeleteAutomation` | The horizontal encoder held and back pressed delete automation too |
| `ShiftAndTheHorizontalEncoderChangeTheClipsLength` | Shift and the horizontal encoder shorten and lengthen the clip a step at a time, the grid greying past its end |
| `ShiftAndTheHorizontalEncodersPressDoubleTheClip` | Shift and the horizontal encoder's press double the clip, its automation repeated |
| `SelectAndShortcutPadsChooseTheParameter` | Select and a parameter's shortcut pad choose the parameter shown, and Affect Entire goes back to the overview |
| `AnOverviewPadOpensItsParameter` | On the overview, a parameter's pad opens it in the editor |
| `AGoldKnobTurnsAHeldRoutesStep` | A gold knob turns a route's held step, its indicators from the middle |
| `AKitsEditorEditsItsRowOrTheKit` | A kit's editor edits its selected row's sound, or with Affect Entire the kit's own parameters |
| `AffectEntirePressedOnADrumsRouteOpensTheKitsOverview` | AFFECT ENTIRE pressed with a drum's route shown opens the kit's overview, the kit's lookup finding nothing for the route rather than reading far outside the kit's parameters (froze the device) |
| `ALookupFindsNothingOutsideItsOutputsParameters` | A parameter looked up in a clip finds nothing where its output hasn't that kind of parameter or none at the id: an audio clip's patched parameter or route, a synth's set parameter at a route's id, a CV clip's patched parameter (E411) |
| `AClipChangedToAnotherOutputTypeInTheSongViewOpensItsAutomationOverview` | A clip changed to CV or MIDI in the song view, its automation editor left on a synth's parameter, opens on its automation overview (E411 for CV on every build) |
| `AMidiClipsCCRunsToOneHundredAndTwentySeven` | A MIDI clip's CC runs from 0 to 127, which its display shows as is |
| `TheArrangementsEditorEditsTheSongsParameters` | The arrangement's editor edits the song's parameters, the grid greying past the arrangement's end |
| `ShiftingInTheClipViewLeavesAutomation` | Shifting the notes in the clip view leaves automation, by default |
| `ClearingInTheClipViewLeavesAutomation` | Clearing the notes in the clip view leaves automation, by default |
| `NudgingANoteLeavesAutomation` | Nudging a note in the clip view leaves automation, by default |

The integrated tests chain the view's gestures and the firmware's other parts as a user would, checking what's shown
at each step:

| Test | Shows |
| --- | --- |
| `AutomationDrawnInTheViewSurvivesTheClipViewAndASave` | The clip button goes from the clip view to the automation view's overview, where a parameter's pad opens it; what's drawn there survives going back to the clip view and returning, and a save and load, which reopens the editor on it |
| `ATwoPageClipsPagesAreDrawnAndShownApart` | A clip two pages long: each page is drawn and shown apart, the horizontal encoder scrolling a page a detent and no further than the last |
| `ZoomingOutShowsBothPagesOnOne` | Zoomed out, both pages show on one; zoomed back in, one page again |
| `PadSelectionsCursorStaysOnItsColumnThroughAScroll` | Pad selection mode's cursor stays on its column through a scroll, and the gold knobs turn that column's step on the page scrolled to |
| `APageCopiedPastesOntoAnother` | A page copied and pasted on another is drawn there |
| `PastingOnAPagePastTheClipsEndPastesNothing` | A row longer than its clip lets the editor scroll to a page past the clip's end; pasted there, automation pastes nothing, leaving no node past the end, and the display says "Can't paste automation"; a pad pressed afterwards edits its step |
| `PastingInTheClipViewOnAPagePastTheClipsEndPastesNothing` | The clip view scrolls past the clip's end to a longer row's too; learn, shift and a gold knob's press paste nothing there, leaving no node past the end, and the display says "Can't paste automation" |
| `EachEditIsUndoneAndRedone` | Back undoes a pad, a long press, a held pad's gold knob turn and a deletion in turn, each shown as it was, and shift and back redo them |
| `LengthChangesAreUndoneAndRedone` | Back undoes a change of the clip's length and a doubling, zooming back, and shift and back redo them |
| `PlaybackPlaysEachDrawnStep` | Played back on the internal clock, a parameter drawn in steps takes each step's value as playback reaches it, which the display and the gold knobs' indicators show |
| `PlaybackPlaysALongPresssRampSmoothly` | Played back, a long press's ramp rises smoothly through each step, from the value drawn at its start |
| `StoppingPlaybackShowsTheClipValueAgain` | Playback stopped on a step whose value the UI timer has already shown: the display and the gold knobs' indicators show the clip value again, not the value last played (issue #5460) |
| `StartingPlaybackShowsTheValuePlaying` | Playback started on a step whose value the sound already has, as the last stop left it: the display and the gold knobs' indicators show the value playing |
| `StoppingPlaybackInTheClipViewShowsTheClipValueAgain` | Playback stopped in the clip view: the gold knobs' indicators show the clip value again, not the value last played, for a synth's delay a held note automated over the whole clip |
| `StoppingPlaybackInAMidiClipsViewShowsTheClipValueAgain` | The same for a MIDI clip's CC |
| `StartingPlaybackInTheClipViewShowsTheValuePlaying` | Playback started in the clip view on automation covering the whole clip: the gold knobs' indicators show the value playing, though it never changes as it plays |
| `PlayingWithTrackLinkOnShowsTheTracksValueInTheClipView` | With Track Link on, the clip view's gold knob indicators show the track's value, which a turn edits, not the automation playing, while playing and once stopped |
| `PlayingAMidiClipWithTrackLinkOnShowsTheTracksValueInTheClipView` | The same for a MIDI clip's CC |
| `RecordingWithTrackLinkOnShowsTheValuePlayingInTheClipView` | Recording automation with Track Link on, the clip view's gold knob indicators show the value playing, as a turn records; stopped, the track's value again |
| `UndoInPadSelectionModeShowsTheSelectedPadsValue` | In pad selection mode, an undo or redo of a selected pad's gold knob turn shows the pad's value as it then is, and two selected pads' values, on the display and the gold knobs' indicators |

A test plays back as the audio engine does, which the tests don't build: each tick actioned as it falls due, and the
synth's automation interpolated through each render window between them. The UI timer which shows the value playing
runs as on the device, only once it's due, and playback stops as the play button stops it.

## The arranger

`arranger_view_tests.cpp` drives the arranger view through its pads, buttons and encoders, as on the device, on the
song's synth, kit and audio output rows, and undoes and redoes its edits with the back button.

| Test | Shows |
| --- | --- |
| `UndoingInsertedTimeMovesEachInstanceBack` | Time inserted at the arranger's start is undone and redone for every instance, also two on a row starting closer together than the time inserted, which stay in order |
| `ShiftAndAnInstancePressedChangeOnlyThatInstance` | Shift and an instance pressed make it white, and its release deletes nothing, though the last tap deleted an instance |
| `UndoingADragPastTheStartScrollsToTheStart` | An instance dragged left past the arrangement's start, undone and redone, leaves the arranger at the start, where a pad makes an instance at the start, not before it |

The arranger loop's tests (`ArrangerLoopTests`) also play the arrangement, on the clock's ticks, and read which pad the
play-head is on and whose instance plays there:

| Test | Shows |
| --- | --- |
| `WithTheSettingOffTheresNoLoop` | With the community setting off there's no lane and no looping, and a loop saved with the song stays as it was |
| `AnUntouchedLoopIsAsLongAsTheArrangement` | An untouched loop ends with the arrangement, and the lane shows it as instances are added, lengthened, dragged or deleted, and after an undo |
| `AnUntouchedLoopFollowsEditsWhilePlaying` | An instance added or deleted while playing counts the same round |
| `ATappedMarkerBlinksUntilItsPlaced` | A tapped marker blinks, the next tap places it, and a tap on it leaves it where it is |
| `AMarkerPutPastTheOtherTakesItAlong` | A past B, or B before A, moves both, the loop keeping its length where there's room |
| `MarkersSharingAPadTakeTurns` | Zoomed out until A and B share a pad, taps on it choose A, then B, then neither |
| `PlaybackGoesRoundTheLoop` | Playback goes round from B to A, what's there playing each time, and the clock counts on |
| `GoingRoundLeavesTheViewAlone` | A tap on an instance as playback goes round still deletes it, and the view's scroll position stays |
| `AClipFromBeforeAPlaysInItsPlace` | A clip coming in from before A plays from where it would be at A |
| `ANoteSoundingAtBEnds` | A note sounding at B ends there, though its clip doesn't play at A |
| `BMayBePastTheLastInstance` | Playback goes on through the silence up to B, and the arranger scrolls that far |
| `ATapInAnEmptyArrangementPlacesB` | In an empty arrangement a tap places B |
| `PlaybackStartedPastBRunsToTheEnd` | Started past B, playback runs on to the arrangement's end |
| `MarkersMoveWhilePlaying` | Markers moved while playing count at once; a B put behind the play-head isn't reached |
| `BPutOnThePadPlayingIsReached` | A B put a tick ahead of the play-head is reached |
| `TheMutePadSwitchesLoopingOffAndOn` | The lane's mute pad switches looping off and on, also while playing |
| `TheMutePadWorksInTheViewsOnTopOfTheArranger` | It does in performance view and arranger automation view too |
| `PlayWithTheLoopHeldStartsFromA` | Play with a pad inside the loop held starts, or restarts, from A |
| `PlayWithTheLoopHeldSwitchesFromTheSessionToA` | While session clips play, it switches to the arrangement at A |
| `NoLoopingWhileRecordingOrExporting` | Recording the arrangement and exporting stems run past B |
| `RecordingAnArrangementResetsTheMarkers`, `ClearingTheArrangementResetsTheMarkers` | A new or cleared arrangement isn't looped by the old one's markers |
| `TheLoopGoesTogetherWithLoopSong` | With Loop Song on too, B goes back to A and the arrangement's end to its start |
| `TheSongsAutomationGoesRoundWithTheLoop` | The song's own automation plays from A again each time |
| `PlaybackFollowingAnExternalClockGoesRoundTheLoop` | Playback following a MIDI clock goes round too |
| `TheLanesAuditionPadMakesNoOutput` | The lane's audition pad makes no output, as an empty row's would |
| `TheLaneIgnoresPadsWhileAnInstanceIsHeld` | With an instance held the lane's pads do nothing |
| `TheLaneScrollsWithTheOutputs` | The lane stays below the bottom-most output as they scroll |
| `TheLoopIsSavedWithTheSong`, `AnUntouchedLoopIsntSaved`, `ADamagedLoopLoads` | The loop is saved and loaded, adds nothing to the file while untouched, and loads from a damaged one |

## Values

The value tests read a parameter as the sound engine reads it, not as an edit stores it (`render_values.h`): a
patched parameter through the sound's patcher, or a voice's as a note starts, with each route's source at a fixed
value; a MIDI clip's CC as its output sends it; and an unpatched parameter through the function rendering converts it
with, where it has one:

- a sound's or a kit's arp parameters, as the arpeggiator reads them
  (`ArpParams::of()`);
- a kit's or an audio output's volume and pitch, as its render does (`GlobalEffectableForClip::RenderAdjustments`);
- the delay's amount and rate of a kit, an audio output or the song, as the delay's working state has them
  (`GlobalEffectable::createDelayWorkingState()`);
- the filters' frequencies, resonances and morphs of a kit, an audio output or the song, as its filters are configured
  with them (`GlobalEffectable::setupFilterSetConfig()`, read back through `FilterSet::lastConfig()`);
- anything's stutter rate, as a stutter plays at it at the song's tempo (`Stutterer::getStutterRate()`).

Rendering converts the other unpatched parameters inline, where a test can't call it, and those are read as rendering
reads them before converting, the clip's value layered on its baseline (`ParamManager::getUnpatchedValueForRender()`;
see below). Their values were recorded from main. A change to the parameter code should leave each one as
recorded.

| Test | Shows |
| --- | --- |
| `ASynthsKnobsRenderAsRecorded` | Each gold knob of a synth, in each of its 8 modes, swept through its range through `View::modEncoderAction()`: the parameter or route it reaches, its kind, and the value rendered at the ends, the middle and either side of it |
| `AKitsDrumsKnobsAndItsOwnRenderAsRecorded` | The same for a kit's selected drum, then, with affect-entire, the kit's own |
| `AnAudioOutputsAndTheSongsKnobsRenderAsRecorded` | The same for an audio output, and for the song with affect-entire on |
| `AMidiClipsKnobsSendAsRecorded` | The same for a MIDI clip's knobs, each assigned a CC |
| `AbsoluteCCsRenderAsRecorded` | A CC learned to every parameter of each instrument: each patched, unpatched and sequencer parameter of a synth and of a drum, a route from LFO 1 to each of the synth's patched parameters, each unpatched and sequencer parameter of a kit, and each unpatched parameter of an audio output, at CC 0, 1, 32, 63, 64, 65, 96, 126 and 127 |
| `RelativeCCsRenderAsRecorded` | The same, from a relative controller's steps |
| `OneNumberIsPortamentoToASoundAndTheModFXRateToAKitOrAudioOutput` | Portamento and the mod FX rate share a number: one CC learned to it on a synth, a kit and an audio output reaches each one's own parameter, renders there, and changes nothing else; each has its own name |
| `EveryParameterLoadsBackAsSaved` | A song with a synth, a kit with a drum, an audio output and a MIDI clip, every parameter of each set apart, with routes, CCs, expression and automation, saved through `Song::writeToFile()` and loaded through `Song::readFromFile()`, loads back with each value, route and node as it was. A sound's volumes which only routes reach are fixed at 0 and aren't saved; the song's tempo is set as its knob sets it. |
| `ANewSongsTracksAreCreatedWithTrackLinkOn` | A new song's synth, kit, audio track, MIDI track and CV track, each made as the firmware makes a new one, have Track Link on |
| `ASongFromBeforeTrackLinkLoadsWithItOn` | A song saved before Track Link, which writes no `trackLink`, loads with every track's Track Link on |
| `EachTracksTrackLinkLoadsBackAsSaved` | Each track's Track Link, on or off, loads back as saved |
| `EveryParameterLoadsBackFromACard` | The same song saved to a card as the song save screen saves it and loaded from it as the song load screen loads it. The writer and reader go a cluster at a time, and the song is longer than one, so its values and nodes cross clusters' ends; in memory, the writer is given room for the whole song. |
| `ASongsTempoAutomationFromACardPlaysInTheArrangement` | A song with its own tempo of 97.50 BPM, tempo automation (120 from the start, ramping to 137.25 by tick 192, 90.50 from tick 384) and its synth's clip in the arrangement, saved to a card and loaded back: it plays its own tempo in session, and in arrangement playback (`Arrangement::setupPlayback()`, `resetPlayPos()`, `doTickForward()`, on the internal clock with the arrangement the playback mode) each node's tempo, 128.62 started half way up the ramp, 137.25 after it, and 90.50 played on to the step; leaving the arrangement, its own tempo again. Rendering moves a ramp along between ticks (`Song::renderAudio()`), which the tests don't run, so the ramp is checked where playback starts. |

### Recorded values

Each value test's values are in a text file of its own in `recorded/`, a line for each thing it reads: a key, then
`: `, then what it read. A gold knob's key is its owner, mode and knob, and its line names the kind of parameter and
the parameter it reaches; a learned CC's key is its owner and parameter. Parameters are named as a song file names
them, so a line keeps its key when parameters are renumbered. The test (`recording.h`) fails on a line which differs,
a key read with no line and a line no longer read, showing each as `-` recorded and `+` read.

A fix which changes values re-records them, and the files' diff shows which changed:

```sh
DELUGE_RECORD=1 build/tests/unit/instruments/InstrumentTests -g LearnedCCValueTests
```

Recording passes whatever's read, so a re-recorded diff is what review checks; CI never records.

## The arp freeze

`arp_freeze_tests.cpp` freezes a clip as the menu does: the sound editor is opened from the clip view, the arp pattern
menu's FREEZE is selected, which opens its confirmation, and the confirmation's select freezes the clip, leaves the
sound editor and shows a popup, which each test reads. A refusal leaves the clip as it was and the menu open. The
clip is a bar of 16ths, its arp going up over 2 octaves (a kit's over 1, its keys being rows).

| Test | Shows |
| --- | --- |
| `FreezingWritesTheArpeggiatedNotes` | A chord's notes are replaced by the arp's, the arp switched off, and the clip view shown |
| `EighthsTripletsAndDottedNotesAreFrozenAtTheirPeriod` | 8ths, triplets and dotted notes are frozen at their period |
| `AnUnsyncedArpIsFrozenEvenlySpaced` | An unsynced arp is frozen at the song's tempo, evenly spaced, up the chord |
| `NotesFillingAPingPongClipKeepThePatternGoingAsItTurns` | Notes filling a ping-pong clip keep the pattern going as it turns, as when playing |
| `AReversedClipIsWrittenOutAsItSounds` | A reversed clip is written out as it sounds, playing forwards |
| `APingPongClipIsWrittenOutForwardsThenBackwards` | A ping-pong clip is written out forwards then backwards, over twice its length |
| `ARowWithItsOwnLengthIsWrittenOutUntilItLinesUp` | A row of its own length is written out until it lines up with the clip again |
| `ARowWithItsOwnDirectionIsWrittenOutAsItSounds` | A row playing backwards is written out as it sounds |
| `APingPongRowWithItsOwnLengthInAReversedClipIsWrittenOut` | Both together, in a reversed clip |
| `UndoRestoresTheClipAndRedoFreezesItAgain` | Undo brings back the notes, layout and arp; redo freezes again, the same |
| `AMutedRowInTheWayIsRefused` | The arp playing a note on a muted row is refused |
| `AutomationRefusesAFreezeWhichChangesTheLayoutAndIsKeptOtherwise` | Automation refuses a freeze writing out a ping-pong clip, and is kept by one keeping the clip's layout |
| `AutomatedNoteProbabilityIsRefused` | Automated note probability, which would randomize the frozen notes, is refused |
| `FreezeWithTheArpOffShowsItIsOff` | FREEZE with the arp off shows it is, and freezes nothing |
| `FreezingIsRefusedWhileRecording` | Freezing while recording is refused |
| `TooLongOrTooManyNotesIsRefused` | Rows only lining up after about a million ticks, or more notes than a clip holds, are refused |
| `AKitsArpIsFrozenIntoItsRows` | A kit's arp is frozen into its rows, rows of their own length or direction written out, a row outside the kit arp and the rows' own arps left as they are |
| `UndoBringsBackAKit` | Undo brings back a kit's notes, rows and kit arp |
| `AKitArpPlayingARowOutsideItIsRefused` | The kit arp playing a row not in it, or muted, is refused |
| `AKitWithNothingGoingToItsArpIsRefused` | A kit with no row in its arp has nothing to freeze |
| `AnEmptyKitRowIsLeftAsItIs` | An empty kit row of its own length and direction doesn't take part, so the clip keeps its length and automation |
| `FillNotesAreLeftOutOfTheArpAndKept` | Fill notes don't go to the arp, and are kept |
| `FillNotesOnFrozenRowsAreKept` | Fill notes on rows going to the arp, or which the arp plays, are kept beside the frozen notes |
| `FillNotesInTheWayOrToBeWrittenOutAreRefused` | A fill note where the arp plays, or on a row to be written out, is refused |
| `ANoteOutsideTheScaleBecomesAnAccidental` | A note outside the scale (an octave kept at 127) is frozen as an accidental, the scale unchanged |
| `ChordNotesAbove127AreLeftOut` | Chord notes above 127, which rows can't hold, are left out, on a synth and a MIDI clip |
| `MidiAndCvClipsAreFrozen` | A MIDI clip's and a CV clip's arps are frozen as a synth's |
| `AsPlayedChordsKeepTheOrderPlaybackGivesThem` | "As played" chords keep the order playback gives their notes, also frozen again after an undo |
| `GateAndGlideSetHowLongNotesLast` | A 95% gate's notes end 2 ticks early, a full gate's touch, and glides overlap by a tick |
| `ArrangementInstancesKeepTheirLengths` | The clip's arrangement instances keep their lengths through the freeze, undo and redo |
| `AClipArmedToStopStaysArmed` | A playing clip armed to stop stays armed through the freeze, undo and redo |
| `UndoAfterNewRowsMovedOthersLeavesNoFrozenNotes` | Undo after new rows moved others in memory leaves no frozen notes behind |
| `AnUnsyncedLockedRandomizerStartsAgainEachPass` | An unsynced arp's locked randomizer starts its sequence again each pass of a ping-pong clip, and is reset once frozen |

## MIDI Follow

`midi_follow_tests.cpp` checks MIDI Follow's own state: its mapping file (`MIDIFollow.XML`), written to a card held in
memory and read back into emptied mappings, and its default mappings (`MidiFollow::initDefaultMappings()`). A parameter
that's both a sound's and a kit's or an audio clip's own is listed once in the file, and its CC maps both. MIDI Follow's
CCs and feedback for each arp parameter are with the arp's tests, and its CCs reaching the current clip, its track
channels and its echo filter with the instrument input tests.

| Test | Shows |
| --- | --- |
| `MidiFollowsDefaultMappingsAgreeEachWay` | Each CC's parameter has that CC, and each parameter's CC maps back to it, for the sound's parameters and the global ones |
| `ASharedParametersGlobalTwinHasItsCCByDefault` | A global parameter with a sound parameter's name in the mapping file has that parameter's CC by default, as reading the file gives it: the arp's parameters, the compressor's threshold, and swap and glide probability among them, so their CCs reach a kit's and an audio clip's own parameters without `MIDIFollow.XML` |
| `MidiFollowsMappingFileLoadsBackEachSoundMappingAndTheKitsArpRate` | MIDI Follow's mapping file, written to a card and read back, maps each CC to the sound parameter it did, and the kit's arp rate's CC to it |
| `MidiFollowsMappingFileLoadsBackEachGlobalMapping` | MIDI Follow's mapping file, written to a card and read back, maps each CC to the global parameter it did, and each to its CC: the defaults map a parameter both collections have to both on its one CC, as the file does |

## Parameter collections

A clip's parameters, and a kit row's, are held in collections: a sound's unpatched and patched parameters, its patch
cables and its expression, a kit's or an audio output's own parameters, a MIDI clip's CCs, and the sequencer's
collection, which every synth, kit and MIDI clip and every sound kit row has, empty for now, for the parameters which
change what plays rather than how it sounds. Many operations go through every collection a clip's parameters hold. `param_collection_tests.cpp` automates a parameter in every
collection of a synth's clip, a kit's clip and its row, a MIDI clip, a CV clip and an audio clip, then runs each
operation and checks every collection. A collection of a kind the tests give no parameter fails them all
(`laneIdFor()`), so a new collection is checked by every test once it's given one; only the sequencer's, while it has no
parameters, is passed over.

| Test | Shows |
| --- | --- |
| `EveryCollectionTakesAutomation` | Every collection takes automation, and the list of them all, where a new one shows first |
| `AutomationInAnyOneCollectionIsPlayed` | Automation in any one collection makes its clip play automation, and none makes it play none, but a MIDI collection always says it may have some |
| `PlaybackPlaysEveryCollection` | Setting a clip's position, and playing on from it, sets every collection's value from its automation |
| `ShiftingAutomationShiftsEveryCollectionButExpression` | A clip's shift with its automation shifts every collection but MPE expression |
| `ShiftingTheSequenceShiftsOnlyExpression` | A shift of a clip's notes shifts MPE expression, and no other collection |
| `NudgingAutomationMovesEveryCollectionsNode` | A nudge at a position moves every collection's node there, expression's too |
| `NudgingANotesRegionMovesEveryCollectionsNodeButExpressions` | A nudge of a note's region moves every collection's node there but expression's |
| `ClearingAutomationClearsEveryCollectionButExpressionAndUndoRestoresThem` | Clearing a clip's automation clears every collection but expression, and undo restores them |
| `ClearingTheSequenceClearsOnlyExpression` | Clearing a clip's notes clears expression, and no other collection |
| `RepeatingAClipRepeatsEveryCollection` | Lengthening a clip with repeats repeats every collection's automation |
| `ChoppingAClipTrimsEveryCollection` | Chopping a clip trims every collection, one left with a single value keeping it as its clip value |
| `ACloneCopiesEveryCollection` | A clone has its own copy of every collection's automation |
| `AFlattenedCloneOfAReversedClipReversesEveryCollection` | A reversed clip's flattened clone has every collection's automation reversed |
| `ChangingAClipsTypeAndBackRestoresEveryCollection` | A synth clip changed to MIDI and back gets back its collections from the song's backups, and the MIDI clip's CCs from the clip's; expression stays with the clip |
| `EveryCollectionsAutomationLoadsBack` | A saved song loads back with every collection's automation |
| `EveryCollectionsAutomationLoadsBackFromACard` | The same, saved to a card and loaded from it as the song save and load screens do |
| `EachInstrumentClipAndSoundKitRowsSequencerCollectionHoldsItsArpsParameters` | Each synth, kit and MIDI clip and each sound kit row has one sequencer collection, last of its main collections and before expression, holding its arpeggiator's parameters: a sound's 15, and a kit's those and its arp rate. A MIDI clip's is empty, its arp's parameters kept with its arp settings for now; a CV clip, an audio clip and the song have none. A sound with expression then uses all five of its manager's slots |
| `TheArpsParametersStartInTheSequencerCollectionAtTheirDefaults` | The arp's parameters start in the sequencer collection as they did in the unpatched one: the gate at its middle for a sound and its most for a kit, note probability at its most, the kit's arp rate at its middle, the rest at their least |
| `AnUnpatchedCollectionKeepsNoRoomForTheArpsParameters` | With the arp's parameters moved out, every unpatched collection has room for 28 parameters, not 16 more |
| `ACloneHasItsOwnSequencerCollection` | A clone of each clip has its own sequencer collection, where the original has one |
| `ChangingAClipsTypeAndBackKeepsOneSequencerCollection` | A synth clip changed to MIDI, back, and to MIDI again has each output's collections, with one sequencer collection each time |
| `ASavedSongLoadsBackWithItsSequencerCollections` | A song saved to memory, and to a card, loads back with each sequencer collection |
| `EveryParametersAutomationAndExpressionInEveryClipAndTheSongLoadsBackFromACard` | Every parameter of every collection automated, with three nodes and a ramp: a synth's, a kit's, its row's drum's, an audio clip's, a MIDI clip's CCs 0 to 119 (`kNumRealCCNumbers`), each sound's, row's, MIDI and CV clip's expression (all three dimensions), each route, and the song's own parameters, its tempo given tempos in hundredths of a BPM. Saved to a card and loaded back, each value and node loads as saved. Only what nothing sets is left unautomated: a sound's volumes which only routes reach, and a kit's and an audio output's own tempo. The song's parameters load at their own values, not where their automation starts: a song loads into session playback, and only arrangement playback plays its automation (`Song::readFromFile()`). Presets keep neither automation nor expression, so this is where both are checked. |

## The arp's parameters

`arp_param_tests.cpp` reaches the arp's parameters each way the firmware does, on a synth, a kit's drum and a kit with
affect-entire, with the arp on, so a change to where they're kept is checked through each: the 15 a sound, a kit and
an audio output share (`UNPATCHED_FIRST_ARP_PARAM` to `UNPATCHED_LAST_ARP_PARAM`) and the kit's arp rate. A synth's
arp rate is patched, and its routes and knobs are checked with the other patched parameters'. Each test's values are
recorded (`recorded/`, see [Recorded values](#recorded-values)), keyed by the parameter's name in a song file, not by
its number or the kind of collection holding it, so they stay as recorded when parameters move. MIDI Follow's feedback
is read where the firmware sends it, the MIDI DIN port's buffer (`midi_out.h`).

| Test | Shows |
| --- | --- |
| `EachMidiFollowCCRendersAsRecorded` | Each CC MIDI Follow maps by default, sent on its channel to a synth, a kit's drum, a kit with affect-entire and an audio output, reaches its parameter there and renders as recorded at CC 0, 1, 64, 126 and 127. The kit reaches its own arp parameters on the same CCs as a sound's, and its arp rate on its own; an audio output, which has no arp, reaches none on them |
| `MidiFollowFeedbackSendsEachParameterOnItsCC` | Each parameter MIDI Follow maps, set by its CC, is sent back on it at its value as recorded, all of them when feedback resends everything, then, where there's an arp (not an audio output), only an automated one's, the arp gate's or the kit's arp rate, as automation's feedback sends |
| `EachArpMenuEditsItsParameterAndUndoes` | Each arp menu shown for each owner edits its parameter, renders as recorded, sends MIDI Follow's feedback on its CC, and undoes to what it was |
| `EachArpMenuEditsItsParameterInTheSequencerCollection` | Each arp menu shown for each owner edits its parameter in the sequencer collection, and learns a knob to it there |
| `MidiFollowsArpCCsReachTheSequencerCollection` | MIDI Follow's arp CCs reach the synth's, the kit drum's and the kit's parameters in the sequencer collection, the kit's arp rate on CC 51; an audio output, which has no arp, reaches nothing on them |
| `EachArpParametersAutomationPlaysIntoTheArpeggiator` | Each arp parameter automated from the loop's start and half way renders as recorded at each, where playback is put (`ParamManager::setPlayPos()`) |
| `KnobsLearnedFromTheArpsMenusLoadBackWithTheSong` | A CC learned from each arp menu, as holding learn and turning a controller's knob learns one, reaches its parameter, and for a sound a gold knob learned from each too; the song saved and loaded back, each knob reaches the same parameter. The song names each by the parameter's name, which a load looks up |
| `ASongWritesItsArpParametersAsRecorded` | Each line a song writes naming an arp parameter, as recorded, keyed by its owner (the song, each output and kit drum, each clip after its output, and each kit row after its drum) and its place among that owner's lines: each owner's set apart, the gate automated, and the knobs above learned. A move of where they're kept writes each arp's values by the same names, which firmware from before the move reads; an audio output and the song, which have no arp, write none |
| `ARandomizerMenuIsShownByTheArpOfTheSoundItsOpenedFor` | A randomizer menu is shown by the arp of the sound it's opened for, not the one edited before: the sound editor sets its sound and arp settings before it asks the menu (`SoundEditor::setup()`) |

### What the arp plays

The `ArpOutputTests` group, in the same file, plays sequenced notes and hears what comes out (`heard_notes.h`): the
song ticks, voices start and the clip's output renders in the audio routine's order, each render cut short at the
next tick, once before play too as the routine renders while stopped. A host test lets voices start at once
(`firmware_host::voicesStart()`), where otherwise no render runs to start them in. Each note heard is recorded with
its sound, note, velocity, and when its voice started and released, in ticks. The random numbers start afresh before
each tick and each render, from where in the song it is, so what the arp draws doesn't depend on the tests run before,
nor on how many the voices drew before it, as their noise does while it's on. The kit's drums are
made synths (a saw), so they sound without a sample. The parameters are set from their menus, as turning the select
encoder sets them.

| Test | Shows |
| --- | --- |
| `EachPatternPlaysAsRecordedWithTheArpOnAndOff` | A short note, a long one, a note repeated at different lengths, a chord, overlapping notes and short notes one after another, with the arp off and on, on a synth, a kit's drum (its own arp, the first note's patterns) and a kit (its arp across three rows), play as recorded |
| `EachArpParameterChangesWhatTheArpPlaysAsRecorded` | Each arp parameter shown for each owner, turned from where it starts, changes what the arp plays on a chord (a drum's long note), as recorded. The arp rate is turned with the arp off the tempo, as a synced arp's rate doesn't apply |
| `ArpParametersWhichApplyWithTheArpOffChangeTheNotesAsRecorded` | With the arp off, spread velocity and note probability still change the notes, as recorded. Reverse probability does too, but only a sample's direction, which a synth hasn't got |
| `ASynthsNoteProbabilityAutomatedOnANotesStepApplies` | A synth's note probability automated to 0% on a note's step keeps that note from playing, as the synth reads its arp's parameters as it takes a note |
| `AKitsNoteProbabilityAutomatedOnANotesStepApplies` | With a kit's arp off, its note probability automated to 0% on a note's step keeps that note from playing: the kit's arp reads its parameters as it takes the note (`Kit::noteOnPreKitArp()`) |

## The sound editor's setup

`sound_editor_setup_tests.cpp` opens the sound editor straight on a menu item (`SoundEditor::setup()`), as a shortcut or
a menu opens it, after another sound was edited.

| Test | Shows |
| --- | --- |
| `AnEnvelopesFollowMenuIsShownByTheEnvelopeOfTheSoundItsOpenedFor` | An envelope's follow menu, shown only for an envelope in MPE mode, is shown for a synth whose envelope is, and refused for a drum whose envelope isn't, after the synth was edited |

## Preset files

`preset_file_tests.cpp` puts in a card held in memory (`firmware_host::CardIn`, see `../firmware/README.md`) and saves
a synth's preset to it as the preset save screen does, through the firmware's own file system and writer.

| Test | Shows |
| --- | --- |
| `ASynthsPresetLoadsBackWithItsValues` | A synth's preset saved to the card loads back as the load screen loads one, with its unpatched and patched parameters and a route's strength as they were saved |
| `AMidiClipChangedToASynthLoadsAPresetAndChangedBackKeepsItsCCs` | A MIDI clip changed to a synth (`InstrumentClip::changeOutputType()`) loads the synths' folder's first preset no instrument uses from the card, with its values; changed back to MIDI, it gets back its CC's automation |
| `EverySynthParameterLoadsBackFromItsPreset` | A synth with every parameter set apart and three routes, saved as the preset save screen saves it: its clip keeps each value as the saved values become its baselines (`Output::captureSavedPreset()`), and the preset loads back with each value and route |
| `EveryKitParameterLoadsBackFromItsPreset` | The same for a kit: every parameter of its own and of its row's drum, with routes on the drum |
| `EveryDrumParameterLoadsBackFromItsKitRowPreset` | The same for a kit row's drum saved as a preset of its own, as the kit row save screen saves it (`Kit::captureSavedDrumPreset()`), loaded back into a drum as loading a preset to a kit row does (`StorageManager::loadSynthToDrum()`) |
| `EveryMidiCCsValueLoadsBackFromItsPreset` | The same for a MIDI clip's CCs 0 to 119, which load back as the preset's MIDI values |

A preset keeps values, not automation or expression, so the preset tests compare each value of every other
collection, listed by `param_contents.h`, which the song round trip tests list theirs with too.

Before a clip's type is changed, the test looks for a synth preset as start-up does when it sets up a blank song,
which sets up the browser's file types the load screen's preset lookups read, as start-up does on the device.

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
- No audio is rendered and no note is played. The value tests read what rendering reads, before the DSP turns it
  into sound.
- The conversions rendering does inline, which a test can't reach without the firmware moving each into a function
  of its own: the mod FX, EQ, bitcrushing and sample rate reduction, the sidechain and compressor, reverb send and
  pan, a sound's portamento, the arp's gate and a kit's arp rate, and the song's volume. Those are read before
  rendering converts them, which checks the CC or knob that sets them but not how they render. A kit's arp also clears
  its chord polyphony, chord probability and spread octave after converting them (`Kit::render()`): the tests read
  them as converted.
- Automation's values during playback, but for the automation view's playback tests, and note locks.
- MIDI and CV instruments, and MPE. A member channel's CC to an instrument goes through the same check as the mod
  wheel's test covers, but no test sends one.
- The MIDI engine before it hands a message over: running status, the cables' own handling, MIDI thru.
