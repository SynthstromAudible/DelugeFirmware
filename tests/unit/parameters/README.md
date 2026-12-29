# Parameter unit tests

These tests check the parameter code against the production sources in `src/deluge`, not copies of them. There are
348 parameter tests, in the binaries described below. One of them is only in the build which verifies render
reads.

They cover how a parameter's value is built from its layers (an output's baseline, a clip's offset from it, and
automation relative to the clip value), how those layers are stored, edited, saved, loaded and rendered, and
how Track Link shares baselines between clips,
along with the bugs found while building them.

## At a glance

| File | Binary | Test groups | Covers |
| --- | --- | --- | --- |
| `param_manager_tests.cpp` | `ParameterTests` | `ParamManagerTests` | Allocation, cloning, ownership transfer and destruction of a manager's collections |
| `string_tests.cpp` | `ParameterTests` | `StringTests` | The firmware's `String`, whose copies share their memory |
| `dropped_cable_read_tests.cpp` | `ParameterTests` | `DroppedCableReadTests` | Dropping the patch cables a full sound can't hold without reading them |
| `auto_param_tests.cpp` | `ParameterTests` | `AutoParamTests`, `BoundParamDataTests` | Automation curves, their storage, undo, evaluation and file strings |
| `../parameter_value_tests.cpp` | `UnitTests` | `ParameterValueTests`, `AutomationValueTests` | The value classes' layered arithmetic |
| `parameter_control_value_tests.cpp` | `ParameterTests` | `ParameterControlValueTests` | Which layer a control reads and edits |
| `parameter_io_tests.cpp` | `ParameterTests` | `ParameterIOTests` | The JSON and XML parameter readers |
| `parameter_save_tests.cpp` | `ParameterTests` | `ParameterSaveTests` | Writing parameters to files, and loading them back |
| `midi_param_tests.cpp` | `ParameterTests` | `MIDIParamVectorTests` | MIDI CC storage |
| `param_render_values_tests.cpp` | `ParameterTests` | `ParamRenderValuesTests` | The resolved values rendering reads |
| `track_link_tests.cpp` | `ParameterTests` | `TrackLinkTests` | Track Link, Reset Param Values, preset saves and undo over a real song |
| `tests/32bit_unit_tests/container/` lazy-vector cases | `ParameterTests` | as in `SmallPointerTests` | Curve ownership and the clip-binding tag, from the same source as `SmallPointerTests` |

## How the tests guard against regressions

- **The firmware itself.** `ParameterTests` is built on everything the firmware runs above its hardware
  (`../firmware`), as `InstrumentTests` is: the parameter code, the instruments, clips, song, playback, action logger
  and UI. Only what's below the hardware stands in (`../firmware/unbuilt.h`). No parameter, manager or collection
  algorithm is copied into the tests, so a test can't pass against a copy that has drifted from the firmware.
- **MIDI input through the firmware's dispatch.** A test's CC or pitch bend enters where the MIDI engine hands one
  over, `PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`, and goes on through
  `playback/parameter_input.cpp` to MIDI Follow and to knobs the firmware learned
  (`mod_controllable_audio_midi.cpp`); input which waited for a song's write comes back through the firmware's
  `replayParameterInput()`. A handler which stopped asking to wait, or a replay which reached the wrong handlers,
  fails these tests.
- **A test for each bug found.** Most tests past the basic value model were written for a bug found in review or
  testing. Each was checked to fail with its fix removed, so it would catch the bug coming back. The categories
  below say which kinds of bug each group guards against.
- **Every allocation can fail.** The host allocator can fail a chosen allocation (`failAllocationAfter()`), or a run
  of them (`failAllocationsAfter()`, for containers which retry a smaller size). Tests which loop over every
  allocation point check that an operation which runs out of memory either completes or changes nothing, and
  reports the failure.
- **No leaks, no double frees.** The allocator tracks live blocks, and rejects interior and duplicate frees. The
  runner checks after **every** test that it left no firmware allocation behind (`../firmware/leak_checks.h`).
- **No silent services.** Below the hardware, a question is answered as with nothing connected, and anything else
  fails the test which reaches it, naming the function (`../firmware/unbuilt.h`).
- **Real undo.** Track Link tests record edits into the production action logger and undo and redo them through
  it, so a refused undo is checked to keep the action and the history.

### Bugs these tests were written for

These are the kinds of bug found in review or testing which the tests now guard against. Each test was checked to
fail with its fix removed.

| Bug | How it showed | Tests |
| --- | --- | --- |
| An undo or redo failing after the action had left the history | The logger then discarded every earlier action, or the undo reported success with the route still missing | `AnUndoRefusedForMemoryKeepsTheHistory`<br>`UndoingALinkedClearWithoutASlotForTheRouteIsRefused`<br>`UndoingALinkedClearWithoutARouteSnapshotOrASlotIsRefused`<br>`RedoingAResetWithoutASlotForTheRouteIsRefused`<br>`UndoingAResetWithoutASlotForADeletedRouteIsRefused`<br>`UndoingAResetWhichExchangedRoutesInAFullClip`<br>`UndoingAnActionWhichSwappedRoutesInAFullClip`<br>`ABackedUpManagersCollectionsCountAsPresentForUndo`<br>`UndoingALinkedClearWithoutASharedStrengthSlotIsRefused`<br>`UndoingARouteSwapCountsTheSlotAnUnsnapshottedClearFrees` |
| A linked edit applied to some clips and not others | A full clip skipped, or a zero-strength route left using a clip's last cable slot | `ALinkedEditNeedingAFullClipsSlotChangesNothingButClearingNeedsNone`<br>`ALinkedClearWithoutMemoryDeletesTheRouteEverywhereOrNowhere`<br>`RecallingARouteWithoutMemoryCreatesItInNoClip`<br>`ALinkedEditWithoutMemoryToPatchARouteKeepsEachClipsPatching`<br>`TheFirstLinkedEditMovesARouteAClipCreatedOnItsOwn`<br>`TemplateRoutesMustAllFitInEveryLinkedClip` |
| A template's check missing baselines a late bind captures | The template deleted a clip's routes, or changed its envelope modes, then failed its own edits while reporting success | `SampleTemplateFitCountsTheRoutesALateBindCaptures`<br>`ATemplateAddingNoRoutesBindsTheBaselinesItsEditsNeed` |
| Routes created with a different polarity in each clip | Switching clips changed how a source modulated its destination | `EachUndoAndRedoRestoresThePolaritiesItsDeletionLeft`<br>`ARouteALinkedEditCreatesTakesTheEditedRoutesPolarity`<br>`ARouteALinkedEditCreatesTakesTheMenusPolarityInEveryClip`<br>`SavingAPresetGivesACreatedRouteTheSavedPolarity`<br>`ASongSavesARoutesPolarityWithItsStrength`<br>`RecallingARouteGivesItTheEditedRoutesPolarity` |
| A reset, or its undo or redo, giving a route the wrong polarity | A route came back with the default polarity, not the preset's, the menu's or the one it had, e.g. after reloading the song | `ResetRecreatesARouteWithThePolarityThePresetSaved`<br>`ResetUndoRestoresADeletedRoutesPolarityAfterTheDefaultChanges`<br>`ResetRedoRecreatesARouteWithThePolarityTheResetGaveIt`<br>`ResetRecreatesALinkedMenuRouteWithTheMenusPolarity`<br>`ASongKeepsThePolarityOfEachRoutesBaseline`<br>`UndoingALinkedEditRestoresTheBaselinePolarity`<br>`ReorderedBaselineFieldsKeepRoutePolarities`<br>`UndoingAStrengthEditLeavesAPolaritySavedSince`<br>`RedoWithoutARouteSnapshotGivesCreatedRoutesTheChosenPolarity` |
| Undo of a knob edit giving a deleted route the default polarity | A route turned down to zero, and so deleted, came back from undo modulating differently | `UndoingAnEditWhichDeletedARouteRestoresItsPolarity`<br>`AResetDeletingARouteRecordsOnlyItsValue` |
| Depth automation of a cleared route lost or misplaced | After restoring the route, the depth played flat, shifted twice, or held an old value until its next node | `DuplicatingAClipKeepsTheDepthCurveOfAClearedRoute`<br>`DoublingAClipRepeatsTheDepthCurveOfAClearedRoute`<br>`ARouteClearedDuringASongSaveKeepsItsDepthRoutes`<br>`ShiftingAClipMovesARestoredDormantCurveOnce`<br>`RestoringARouteDuringPlaybackTakesItsDepthUpFromThePlayPosition`<br>`RestoringARouteBetweenEventsTakesItsDepthUpFromTheLivePosition` |
| A parameter changing while the file was written | A saved value mixing two states, a CC written twice, or a polarity paired with another cable's strength | `LayeredStringIsWrittenFromOneCopyWhileTheParameterChanges`<br>`MidiCurveEditedDuringSaveIsWrittenFromOneCopy`<br>`MidiCCAddedDuringSaveIsCreatedAndEachCCIsWrittenOnce`<br>`ExpressionAutomationStartedDuringSaveIsWrittenFromOneCopy`<br>`PresetSaveRetainsSerializedValueWhileAutomationAdvances`<br>`ASongSaveKeepsEachRoutesStrengthAndPolarityTogether` |
| A load losing data without saying so | A curve shortened, or baselines missing, after loading without memory | `ACurveWithoutMemoryForItsNodesFailsTheLoad`<br>`LayeredStringReportsNodesItCouldNotHold`<br>`LoadingSynthBaselinesWithoutMemoryFails` |
| The JSON reader losing the fields after one it didn't know | Parameters after an unknown field, string, literal, decimal number or object value didn't load | `UnknownJsonFieldsAreSkippedWithoutLosingNextParameter`<br>`UnknownJsonValuesIgnoreBracesAndQuotesInStrings`<br>`UnknownJsonLiteralsDoNotConsumeFollowingParameters`<br>`UnknownJsonNumbersDoNotConsumeFollowingParameters`<br>`EmptyJsonParameterTableDoesNotConsumeNextValue`<br>`ANestedJsonParameterValueIsSkippedWhole`<br>`ANestedJsonNamedParameterValueIsSkippedWhole` |
| The JSON reader reading a value of another type | A known parameter's string, boolean or null value, or a number with a fraction or exponent, left the reader inside it, losing the parameters and fields after it | `AJsonParameterValueOfAnotherTypeIsSkippedWhole`<br>`ASongsJsonBaselineOfAnotherTypeIsSkippedWhole`<br>`ASongsJsonRouteBaselineOfAnotherTypeIsSkippedWhole`<br>`ALayeredJsonParameterOfAnotherTypeIsSkippedWhole` |
| A song string or CC read wrongly | Lower-case hex loaded as another value, an unreadable CC string changed the CC, or an older song's CC wasn't sent on the first play | `LayeredStringsReadHexDigitsInEitherCase`<br>`AnUnreadableMidiValueLeavesItsCcAlone`<br>`AnOlderSongsCcIsSentOnTheFirstPlay` |
| Baselines taken after a failed bind treated as real | Reset kept an edit as the baseline, or undo restored zero | `ResettingToBaselinesTakenLateIsRefused`<br>`ACloneTakesWhetherItsBaselinesMayBeLate`<br>`APresetSaveAllowsResettingToBaselinesTakenLate`<br>`UndoingALinkedEditAfterAFailedBindRestoresTheClipValue` |
| A value past a parameter's range clamped by an edit | A hidden overshoot lost, so the value came back wrong after moving into range | `ClipEditRetainsUnclampedCurveOvershoot`<br>`PastingACurvePastTheRangeKeepsItsShape`<br>`HoldingARegionKeepsItsValuePastTheRange`<br>`UndoPreservesScalarOvershootAfterLinkedBaselineChange`<br>`RebindingSamePresetPreservesClippedOvershoot`<br>`RecordingIntoTheArrangementCopiesAClipValuePastItsRangeWhole`<br>`ArrangementRepeatCopiesAnAutomatedValuePastItsRangeWhole`<br>`ArrangementRepeatWithoutTheAutomationCopiesTheWholeValueUnderIt`<br>`AnAutomatedArrangementRepeatTakesTheValueAnUnautomatedSourcePlays`<br>`AnArrangementRepeatStartsWhereTheLastOneEnded` |
| A curve's last node deleted by an edit of time | Deleting arranger time, or nudging a step onto the only other, emptied the curve, so the passage played the clip value under it | `DeletingArrangerTimeKeepsTheStepBeforeTheCut`<br>`NudgingAStepOverTheLoopEndOntoTheOtherKeepsItsValue`<br>`DeletingArrangerTimeOverEveryStepKeepsTheValueAfterTheCut` |
| An arranger cut through the last automation step losing the passage after it | With an earlier step left, the step cut was deleted, so the music after the cut played the earlier step's value | `DeletingArrangerTimeThroughTheLastStepKeepsTheValueAfterTheCut` |
| An arranger cut changing what plays either side of it | A node just before the cut left the passage after it ramping from the wrong value, a cut ending on a ramp's node turned the held passage before it into a fade, and one taking a ramp's first node changed the intro; without memory a cut flattened the fade before it, and a cut within the intro added nodes and, without memory, left later steps out of time; a cut across a flat ramp added nodes, and one without memory changed the start of the song | `DeletingArrangerTimeKeepsBothPassagesAsTheyPlayed`<br>`DeletingArrangerTimeAddsNoNodeItDoesntNeed` |
| Undoing an arranger insert changing a fade | Undo cut the inserted time out of the fade it had stretched, so the fade before the insert point stayed stretched | `UndoingAnArrangerInsertRestoresTheFadeItStretched` |
| An arranger cut flattening a ramp before it | A fade running into the cut, or across it, held still before the cut or ramped at another slope | `DeletingArrangerTimeKeepsARampRunningIntoTheCut` |
| A linked edit during a song save splitting clips | Clips written before and after the edit loaded at different offsets from the baseline, or without a cleared route, or a route saved with another's strength or polarity, so switching clips changed the sound | `ALinkedEditDuringASongSaveKeepsClipsSavedTogether`<br>`ALinkedClearDuringASongSaveKeepsTheRouteInEveryClip`<br>`ASongSaveKeepsEachBaselineSlotsRoute`<br>`ASongSaveKeepsARoutesStrengthAndPolarityAsTheyWere` |
| Edits made during a song save ending otherwise than after it | Edits held in a queue imitated the edit path and kept diverging from it: a controller's steps or return lost, a retried route lost or recalled with the old strength, polarities taken from the wrong clip, repeated clears filling the queue, a relative turn refused at the route limit still counted, a clear after a failed bind dropped. MIDI input now waits as raw messages and goes through the edit path afterwards. A recorded sweep made during a save no longer loses its timing | `MidiInputDuringASongSaveEndsAsAfterIt`<br>`AClearSentDuringASongSaveAfterAFailedBindRemovesTheRoute`<br>`ALinkedEditReachingTheSetterDuringASongSaveIsRefused`<br>`AnEditRecordingAutomationDuringASongSaveAppliesAtOnce` |
| A message learned to a recording clip and to another parameter handled twice | The clip's edit was made as the message arrived and again once the song was written, so a relative controller moved it two steps | `ARecordingClipsEditIsntMadeAgainOnceTheSongIsWritten` |
| An edit recorded during a song save with no undo record | The action logger refused its action under the save screen, so the recording couldn't be undone | `AnEditRecordedDuringASongSaveHasUndo` |
| A clip added to the arrangement during a song save | Arrangement recording cloned a clip to the front of the arrangement's clips after their instances were written by index, so an earlier passage loaded with the wrong clip | `AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers` |
| Tests of MIDI input during a save running a copy of the dispatch | The tests re-enacted the dispatch and the learned knob's handler, so they'd pass with the firmware's changed, and didn't show a message handled twice. They now send through the firmware's | `MidiInputDuringASongSaveEndsAsAfterIt` |
| A refused linked edit leaving a MIDI CC in one clip | A MIDI clip's gold knob created the CC in the edited clip before the linked edit was refused for memory, so that clip alone sent and saved it | `AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit` |
| MIDI Follow not following automation | During playback a controller's ring or fader stayed at the clip value while the automation moved, or showed a linked edit which had failed | `MidiFollowTracksTheValuePlayingDuringPlayback`<br>`AFollowingControllerMovesTheCurveByItsOwnMovement`<br>`AFailedLinkedEditShowsTheStrengthTheRouteHas`<br>`AnEditWhichDeletedARouteShowsZero`<br>`MidiFollowShowsAClipNotPlayingAtItsClipValue`<br>`AFollowingControllerSettingTheSameValueAgainChangesNothing` |
| An action recording a change it never made | Redo, after a reset failed for memory, created a route the reset never had | `RedoLeavesARouteAFailedResetNeverCreated` |
| A reset losing history or state it should keep | A reset which changed nothing cleared the redo history, one without memory left a route it zeroed in its slot, undo lost a zero-strength route, or a reset was refused memory for patching it didn't rebuild | `AResetWhichFailsBeforeChangingAnythingKeepsTheRedoHistory`<br>`ResetWithoutMemoryToRemoveARouteChangesNothing`<br>`ResetUndoRestoresAZeroStrengthRouteItDeleted`<br>`AResetChangingNoRouteNeedsNoPatchingMemory` |
| A template refused for memory it didn't need | MPE on a sound without the cables it drops reported insufficient RAM | `ATemplateChangingNoCableNeedsNoPatchingMemory`<br>`ATemplateWhoseCablesAreAllThereNeedsNoPatchingMemory` |
| A full clip reported as out of memory | A template, a linked edit, a control creating a route, a preset save, a reset, or undo or redo, refused for want of a free cable slot or shared strength slot, showed Insufficient RAM rather than Too many patch cables | `ATemplateWithoutCableSlotsShowsTooManyPatchCables`<br>`ALinkedEditNeedingAFullClipsSlotChangesNothingButClearingNeedsNone`<br>`ALinkedEditWithoutASharedStrengthSlotIsTooManyPatchCables`<br>`AnEditCreatingARouteInAFullClipShowsTooManyPatchCables`<br>`SavingAPresetWhoseRouteAFullClipLacksIsTooManyPatchCables`<br>`AResetWhichFailsBeforeChangingAnythingKeepsTheRedoHistory`<br>`UndoingALinkedClearWithoutASlotForTheRouteIsRefused`<br>`UndoingALinkedClearWithoutASharedStrengthSlotIsRefused`<br>`RedoingAResetWithoutASlotForTheRouteIsRefused` |
| A template clearing another clip's patching | The sample or DX7 template, without memory to rebuild another clip's patching, applied and left that clip without it | `ASampleTemplateReservesThePatchingOfEveryClip` |
| A live input making every collection resolve its values again | Continuous pitch bend or a learned CC made every playing track resolve all its parameters on its next render | `ALiveInputUpdatesOnlyItsOwnResolvedValue`<br>`ALiveInputToARouteUpdatesOnlyItsOwnResolvedStrength` |
| A linked edit binding clips which were bound | Each knob detent or incoming CC with Track Link on bound every clip of the track again, walking all its parameters and routes | `ALinkedEditOfAFixedParameterBindsNoBoundClip` |
| A deleted route's slot reading a baseline it no longer has | The slot a deleted route left past the set's cables kept a pointer to its baseline, which resolving the set's strengths read, including after its output freed it | `ADeletedRoutesSlotLetsGoOfItsBaseline` |
| A loaded curve keeping room it doesn't use | A curve of wide offsets kept half as much memory again as its nodes, and one read up to a limit the room of every node in the file | `LayeredStringOfWideOffsetsKeepsOnlyItsNodes`<br>`LayeredStringCutShortKeepsOnlyTheNodesItRead` |
| Playback reading baselines | A playing curve read its clip value, and through it the baseline in SDRAM, at every node and change of play position | `ANodeEventLeavesTheBaselineUnread` |
| Allocating while rendering | A collection's first tick to hold a ramp, which runs inside the render, allocated its step array, and still did for a collection which gained automation without the hooks that allocate it | `AHeldRampFollowsTheCurveThroughEditsWithoutAllocating`<br>`ACloneOfAnAutomatedSetTicksWithoutAllocating`<br>`ARampWithoutAStepArrayPlaysWithoutAllocating` |
| A preset saved while automation played | The preset took the value the curve played at that moment as its baseline, so every other clip's value moved by the difference | `APresetSaveTakesAnAutomatedParametersClipValue`<br>`APresetSaveTakesAnAutomatedRoutesClipStrength`<br>`AMidiPresetSaveTakesAnAutomatedCcsClipValue`<br>`PresetSaveWritesTheClipValueUnderTheAutomation` |
| A song swap leaving backups bound to freed baselines | Deleting the instruments the new song won't play left their backed-up parameters pointing into the baselines it freed | `DeletingHibernatingInstrumentsDeletesTheirBackups` |
| Recording automation making every collection resolve its values again | Each node a recorded knob turn or MPE gesture inserted or deleted made every playing track resolve all its parameters on its next render | `RecordingAutomationLeavesOtherCollectionsResolved` |
| Undo records copying state their change leaves alone | A reset or a knob edit of a clip value copied every automation node of its parameter, and a reset without memory for the copy was refused | `AResetRecordsAnAutomatedParametersClipValueAlone`<br>`AClipValueEditRecordsTheValueAlone`<br>`UndoingAResetOfTheAutomatedSongTempoKeepsItsTempos` |
| A knob or MIDI CC reporting a value that isn't playing | A route's knob showed more than rendering plays; an external synth missed the first CC after loading | `ARoutesKnobShowsTheStrengthPlayed`<br>`AMidiCcLoadsAtItsClipValueSoItsFirstValueIsSent` |
| A control showing another value than a turn or MIDI Follow uses | With a clip selected while another played, the knob indicators and then the automation editor showed the last value its automation reached, while MIDI Follow and a turn used the clip value | `EveryControlShowsWhatATurnEditsOrTheValuePlaying`<br>`ARouteTheClipLacksShowsTheValueATurnEdits` |
| Showing a parameter creating it in one clip | The automation editor's redraw recreated a route the user had just cleared, taking back the slot a replacement needed | `ShowingARouteTheClipLacksLeavesItsSlotFree` |

## Test categories

Each category gives the behaviour its tests protect, what a failure means, and the kinds of bug they guard against.
The tables list every test in the category, with the comment explaining it or, where its name says it all, its name.

### Layered value arithmetic

**Intent.** A value is a baseline plus a clip offset, and automation is an offset from the clip value. These tests
check that arithmetic in the value classes on their own (`ClipParamValue`, `AutoParamValue`).

**Detects.** Offsets which overflow or wrap at the extremes of int32; a hidden overshoot (a clip value carried past
a parameter's range) lost when it's clamped, copied, detached or rebound; rebinding to another baseline changing
what's heard; interpolation which overflows on long, full-width curves.

**Guards against.** Values jumping when a baseline changes, saturated values coming back wrong after an edit moves
them back into range, and ramps that stall or wrap.

| Test | Group | What it checks |
| --- | --- | --- |
| `RecordingIntoTheArrangementCopiesAClipValuePastItsRangeWhole` | TrackLinkTests | Recording an audio clip into the arrangement copies its values to the next clip at each loop. An unautomated value a linked edit pushed past its range is copied whole, so returning the shared value gives every repeat the same gain. |
| `ArrangementRepeatCopiesAnAutomatedValuePastItsRangeWhole` | TrackLinkTests | An arrangement repeat copies the automated value it plays from the clip it repeats. A linked edit can push that value past the range, so the repeat must copy it whole: clamped, lowering the shared value again would leave the repeat quieter than its source until the next node. |
| `ArrangementRepeatWithoutTheAutomationCopiesTheWholeValueUnderIt` | TrackLinkTests | An arrangement repeat without the automation recorded into the one before it copies that one's value as its clip value. A linked edit can have pushed the clip value under the automation past its range, so the repeat must copy it whole: clamped, lowering the shared value again would leave the repeat quieter than the one before it. |
| `AnAutomatedArrangementRepeatTakesTheValueAnUnautomatedSourcePlays` | TrackLinkTests | An automated arrangement repeat keeps its curve against its own clip value, so from an unautomated clip it takes the value that clip plays. Taking the part a linked edit pushed past the range into its curve would play it once the shared value comes back into range. |
| `UneditedClipUsesPreset` | ParameterValueTests | Unedited clip uses preset. |
| `ScalarEditDoesNotChangePreset` | ParameterValueTests | Scalar edit does not change preset. |
| `SharedPresetChangePreservesIndependentClipOffsets` | ParameterValueTests | Shared preset change preserves independent clip offsets. |
| `FullWidthClipDifferencesAreRetained` | ParameterValueTests | Full width clip differences are retained. |
| `ReboundCopyHasIndependentClipValue` | ParameterValueTests | Rebound copy has independent clip value. |
| `BindingDifferentPresetPreservesClipValue` | ParameterValueTests | Binding different preset preserves clip value. |
| `RebindingSamePresetPreservesClippedOvershoot` | ParameterValueTests | Rebinding same preset preserves clipped overshoot. |
| `InterpolationDoesNotOverflowOnLongFullWidthCurves` | ParameterValueTests | Interpolation does not overflow on long full width curves. |
| `SaturatingPlaybackIncrementRetainsWideEndpoints` | ParameterValueTests | Saturating playback increment retains wide endpoints. |
| `FractionMultiplyIsExactBeyondSixtyFourBitProducts` | ParameterValueTests | Fraction multiply is exact beyond sixty four bit products. |
| `SampleIncrementSaturatesForTheWidestNodeOffsets` | ParameterValueTests | Sample increment saturates for the widest node offsets. |
| `SampleIncrementMatchesTheWideCalculation` | ParameterValueTests | Sample increment matches the wide calculation. |
| `ZeroOffsetFollowsSuppliedBase` | AutomationValueTests | Zero offset follows supplied base. |
| `CachedValueTracksBaseAndOffsetChanges` | AutomationValueTests | Cached value tracks base and offset changes. |
| `FullWidthDifferencesAreRetained` | AutomationValueTests | Full width differences are retained. |
| `OvershootSurvivesClamping` | AutomationValueTests | Overshoot survives clamping. |
| `CopiedCacheUsesItsOwnBaseAndOffset` | AutomationValueTests | Copied cache uses its own base and offset. |
| `InterpolationPrecedesClamping` | AutomationValueTests | Interpolation precedes clamping. |
| `RebindingPreservesSaturatedClipAdjustment` | ParameterValueTests | Rebinding preserves saturated clip adjustment. |
| `DetachingFullWidthAdjustmentRetainsBothSigns` | ParameterValueTests | Detaching full width adjustment retains both signs. |
| `RebindingToOppositeExtremePreservesUnclampedValue` | ParameterValueTests | Rebinding to opposite extreme preserves unclamped value. |
| `AdvancingACurrentValueMatchesFullEvaluation` | ParameterValueTests | Advancing a current value matches full evaluation. |
| `RebasedLinkedUndoRestoresTheEffectiveValue` | ParameterValueTests | Rebased linked undo restores the effective value. |

### Manager ownership

**Intent.** A `ParamManager` owns its collections in one shared allocation, with expression parameters allocated
separately. A sound's are its unpatched, patched and patch cable collections and the sequencer's, a MIDI clip's its CCs
and the sequencer's; with expression, a sound uses all five slots, so nothing relies on an empty one after the last. These tests check setup, cloning, ownership transfer ("stealing") and destruction.

**Detects.** Collections which overlap or are misaligned in the shared block; leaks or double frees of collections,
automation nodes and patch destination tables; a clone sharing nodes with its source; a shallow copy not repaired by
`beenCloned()`; expression parameters lost or duplicated by a transfer; and a failed allocation leaving the manager
half set up.

**Guards against.** Crashes and memory corruption when clips are duplicated, deleted or have their instrument
changed, and leaks under memory pressure.

| Test | Group | What it checks |
| --- | --- | --- |
| `PatchedSetupUsesOneAlignedAllocation` | ParamManagerTests | Patched setup uses one aligned allocation, with the sequencer's collection after the patch cables. |
| `DestructionReleasesAllCollectionsAndSharedBlock` | ParamManagerTests | Destruction releases all collections and shared block. |
| `RepeatedSetupPreservesExpressionAndReleasesOldCollections` | ParamManagerTests | Repeated setup preserves expression and releases old collections. |
| `RemovingMainCollectionsRetainsExpression` | ParamManagerTests | Removing main collections retains expression. |
| `CloneOwnsIndependentCollectionsAndAutomation` | ParamManagerTests | Clone owns independent collections and automation. |
| `CloneAllocatesOneMainBlockAndSeparateExpressionBlock` | ParamManagerTests | Clone allocates one main block and separate expression block. |
| `CloneReplacesDestinationMainCollectionsButRetainsExpression` | ParamManagerTests | Clone replaces destination main collections but retains expression. |
| `StealReleasesDestinationAndKeepsBothExpressionsByDefault` | ParamManagerTests | Steal releases destination and keeps both expressions by default. |
| `StealTransfersExpressionWhenDestinationHasNone` | ParamManagerTests | Steal transfers expression when destination has none. |
| `StealDiscardsSourceExpressionWhenDestinationAlreadyHasOne` | ParamManagerTests | Steal discards source expression when destination already has one. |
| `SelfStealDoesNothing` | ParamManagerTests | Self steal does nothing. |
| `SetupFailurePreservesExistingCollections` | ParamManagerTests | Setup failure preserves existing collections. |
| `AKitsSequencerClipValuesTakeABlockOfTheirOwn` | ParamManagerTests | A kit's sequencer collection's clip values take a block of their own, keeping its collections in the allocator's 1 KB class. Setting up fails, freeing what it got, without memory for them. A clone gets a copy of them in a block of its own, before anything else, so failing to get it allocates nothing. |
| `ASoundsUnpatchedSetKeepsItsResolvedValuesInTheSharedBlock` | ParamManagerTests | With patched parameters and cables, the unpatched set's resolved values follow it in their shared block. |
| `EachOwnersCollectionsTakeTheBlocksTheyFit` | ParamManagerTests | Each owner's collections take no more of the allocator's blocks than they fit, as on the Deluge, whose pointers are 4 bytes: an audio clip's or the song's unpatched set and its resolved values one 1 KB block; a kit's those and its sequencer collection, whose clip values take a 256-byte block of their own, as main's kit's resolved values did; and a sound's collections one 4 KB block. |
| `ExpressionAllocationFailureLeavesMainCollectionsIntact` | ParamManagerTests | Expression allocation failure leaves main collections intact. |
| `CloneAllocationFailuresPreserveSourceAndDestination` | ParamManagerTests | Clone allocation failures preserve source and destination. |
| `BeenClonedRepairsShallowCopyWithoutFreeingOriginal` | ParamManagerTests | Been cloned repairs shallow copy without freeing original. |
| `FailedBeenClonedClearsBorrowedPointers` | ParamManagerTests | Failed been cloned clears borrowed pointers. |
| `MIDISetupReplacesPatchedBlockAndPreservesExpression` | ParamManagerTests | MIDI setup replaces patched block and preserves expression. The sequencer's collection shares the MIDI collection's block. |
| `ASoundWithExpressionFillsEverySlot` | ParamManagerTests | A sound with expression has five collections, every slot. A clone has its own five, of the same kinds; stealing it moves all five; destroying both frees everything. |
| `EmptyAndExpressionOnlyManagersCanBeCloned` | ParamManagerTests | Empty and expression only managers can be cloned. |
| `CloneWithoutAutomationKeepsValuesButDoesNotShareNodes` | ParamManagerTests | Clone without automation keeps values but does not share nodes. |
| `CloneKeepsAnUnautomatedParameterSaturatedOffset` | ParamManagerTests | Clone keeps an unautomated parameter saturated offset. |
| `ProductionSorterKeepsRecordsTogether` | ParamManagerTests | The collection source links QuickSorter. Exercise its host pointer arithmetic with records so the test also checks that sorting preserves payloads. |

### Automation curves

**Intent.** Automation nodes are stored as offsets from the clip value, so moving the clip value or its baseline
moves the whole curve without rewriting the nodes. These tests check the curves' evaluation and editing.

**Detects.** A clip-value or baseline change which rewrites nodes, or doesn't move the curve; deleting automation
revealing the wrong value; interpolation across the loop boundary, an infinite timeline or reverse playback picking
the wrong value; a deleted and recreated curve losing its clip binding; a clone sharing or losing its curve.

**Guards against.** Automation that plays differently after an edit, a copy or a reload.

| Test | Group | What it checks |
| --- | --- | --- |
| `UnautomatedValueFollowsClipScalar` | AutoParamTests | Unautomated value follows clip scalar. |
| `NodesStoreOffsetsFromClipScalar` | AutoParamTests | Nodes store offsets from clip scalar. |
| `InterpolatesRelativeNodes` | AutoParamTests | Interpolates relative nodes. |
| `ClipScalarChangeShiftsCurveWithoutRewritingNodes` | AutoParamTests | Clip scalar change shifts curve without rewriting nodes. |
| `PresetChangeShiftsCurveWithoutRewritingNodes` | AutoParamTests | Preset change shifts curve without rewriting nodes. |
| `RestoringScalarToPresetRetainsRelativeCurve` | AutoParamTests | Restoring scalar to preset retains relative curve. |
| `DeleteAutomationRestoresScalarFromBeforeAutomation` | AutoParamTests | Delete automation restores scalar from before automation. |
| `ReadingAbsoluteNodesAndRestoringScalarReconstructsOffsets` | AutoParamTests | Reading absolute nodes and restoring scalar reconstructs offsets. |
| `AutoParamCloneOwnsIndependentCurveAndScalar` | BoundParamDataTests | Auto param clone owns independent curve and scalar. |
| `InterpolatesAcrossLoopBoundary` | AutoParamTests | Interpolates across loop boundary. |
| `InfiniteTimelineHoldsEndpointsOutsideCurve` | AutoParamTests | Infinite timeline holds endpoints outside curve. |
| `ReversePlaybackSelectsLeftValueAtSteppedNode` | AutoParamTests | Reverse playback selects left value at stepped node. |
| `DeletingAndRecreatingCurveRetainsClipBinding` | AutoParamTests | Deleting and recreating curve retains clip binding. |
| `UnboundParametersKeepFullWidthValuesWithoutAllocating` | AutoParamTests | Unbound parameters keep full width values without allocating. |
| `ClonePreservesEvaluatedCurveAndIndependentScalar` | BoundParamDataTests | Clone preserves evaluated curve and independent scalar. |
| `ClearingBindingActivatesStandaloneValueAndRebasesNodes` | AutoParamTests | Clearing binding activates standalone value and rebases nodes. |
| `CloningPreservesUnclampedScalar` | AutoParamTests | Cloning preserves unclamped scalar. |

### Undo of values and curves

**Intent.** Undo swaps a parameter's curve and values with a snapshot. These tests check what the swap keeps and what
it exchanges.

**Detects.** Undo losing the clip-value binding or the live interpolation and override context; an undoable trim
losing playback state, float interpolation or its relative offset; undo after a baseline change dropping a hidden
overshoot; reusing a zero baseline slot disturbing routes bound to another.

**Guards against.** Undo and redo that leave a parameter sounding different from before the edit, especially after
a shared baseline has moved in between.

The trim tests call the production replacement-vector preparation `AutoParam::trimToLength()` uses, then exercise the
real vector ownership and undo and redo state exchange, without the UI's action logger or a clip-length UI.

An edit of a clip value is recorded as the value alone. Its tests check that the record copies no curve, recreates
a route the edit deleted, and moves with a baseline a later preset save shifts.

| Test | Group | What it checks |
| --- | --- | --- |
| `UndoAndRedoSwapCurveOwnershipWithoutLosingScalarBinding` | AutoParamTests | Undo and redo swap curve ownership without losing scalar binding. |
| `UndoKeepsLiveInterpolationAndOverrideContext` | AutoParamTests | Undo keeps live interpolation and override context. |
| `UndoableTrimPreservesPlaybackStateAndSupportsUndoRedo` | AutoParamTests | Undoable trim preserves playback state and supports undo redo. |
| `UndoableTrimPreservesFloatInterpolationAndRelativeOffset` | AutoParamTests | Undoable trim preserves float interpolation and relative offset. |
| `UndoPreservesScalarOvershootAfterLinkedBaselineChange` | AutoParamTests | Undo preserves scalar overshoot after linked baseline change. |
| `ReusingZeroPresetRouteDoesNotChangeDetachedAutomation` | AutoParamTests | Reusing zero preset route does not change detached automation. |
| `ReusingAZeroPresetSlotLeavesOtherZeroRoutesBound` | AutoParamTests | Reusing a zero preset slot leaves other zero routes bound. |
| `UndoPreservesAutomatedScalarOvershootAndRelativeNodes` | AutoParamTests | Undo preserves automated scalar overshoot and relative nodes. |
| `LinkedUndoKeepsWhatARebasedBaselineCannotHoldAsAnOffsetShift` | AutoParamTests | Linked undo keeps what a rebased baseline cannot hold as an offset shift. |
| `AClipValueEditRecordsTheValueAlone` | TrackLinkTests | A control's edit of an automated parameter's clip value leaves its curve as it is, so its undo record holds the value alone, with no copy of the nodes, and undo gives back the value under the same curve. |
| `APresetSaveShiftsAnEarlierClipValueEditsRecord` | TrackLinkTests | A preset save moving a baseline shifts the earlier undo records of every other clip, which keeps its offset, so undoing a clip value edit there gives back its offset against the new baseline. |
| `UndoingAClipValueEditWhichDeletedARouteRecreatesIt` | TrackLinkTests | Editing a route's clip value to zero, over a zero baseline and without automation, deletes the route. Undo of the value alone recreates it at the value it had. |

### Evaluation cache and render values

**Intent.** A curve reuses its evaluated value until a baseline changes, and
each collection keeps resolved values which rendering reads in one load. Playback writes the value it moves
straight into them, while any other change is announced so they're resolved again.

**Detects.** A stale value read after a baseline, clip value or binding change, or after a curve is emptied; a
clone reusing its source's evaluation; playback announcing changes it should write directly, or advancing the
version so every collection resolves again; nested playback scopes not restoring the outer parameter.

**Guards against.** Audio playing an old value after an edit, and the CPU cost of resolving every collection again on
each tick.

Every render read goes through `ParamRenderValues`, as rendering's do, so a stale resolved array fails the test.

| Test | Group | What it checks |
| --- | --- | --- |
| `CollectionReadFollowsBaseChangesWithoutCacheInvalidation` | AutoParamTests | Collection read follows base changes without cache invalidation. |
| `RenderReadReusesCurveValueUntilABaselineChanges` | AutoParamTests | Render read reuses curve value until a baseline changes. |
| `OwnerClipValueEditUpdatesOnlyItsParameter` | AutoParamTests | Owner clip value edit updates only its parameter. |
| `ValueChangesOutsidePlaybackAdvanceTheValueVersion` | AutoParamTests | Value changes outside playback advance the value version. |
| `PlaybackScopeWritesItsParameterWithoutAdvancingTheVersion` | AutoParamTests | Playback scope writes its parameter without advancing the version. |
| `NestedPlaybackScopesRestoreTheOuterParameter` | AutoParamTests | Nested playback scopes restore the outer parameter. |
| `RenderReadOfAnEmptiedCurveFollowsTheClipValue` | AutoParamTests | Render read of an emptied curve follows the clip value. |
| `RenderReadFollowsANewBinding` | AutoParamTests | Render read follows a new binding. |
| `CloneDoesNotReuseTheSourceEvaluation` | AutoParamTests | Clone does not reuse the source evaluation. |
| `FirstReadResolvesEveryValue` | ParamRenderValuesTests | First read resolves every value. |
| `ReadsReuseResolvedValuesUntilAValueChanges` | ParamRenderValuesTests | Reads reuse resolved values until a value changes. |
| `ClipValueEditAfterPopulationIsRead` | ParamRenderValuesTests | Clip value edit after population is read. |
| `BaselineEditAfterPopulationIsRead` | ParamRenderValuesTests | Baseline edit after population is read. |
| `AutomatedParameterReadsItsCurve` | ParamRenderValuesTests | Automated parameter reads its curve. |
| `PlaybackUpdatesTheResolvedValueWithoutARefresh` | ParamRenderValuesTests | Playback updates the resolved value without a refresh. |
| `CloneResolvesFromItsOwnLayers` | ParamRenderValuesTests | Clone resolves from its own layers. |

### Control routing

**Intent.** A control reads and edits the right layer: the clip value normally,
the shared baseline with Track Link,
the automation while recording, and a region when one is selected. These tests call the production
control-value reader and scalar-edit operation.

**Detects.** Reads which need an AutoParam, or allocate a curve or a MIDI CC, just to read a value; an edit of the
clip value which disturbs the curve or the live interpolation state, or loses an overshoot; a patch cable behaving
differently from a fixed parameter.
Also a knob showing a route's layered value rather than the strength rendering plays, and a control of a route the
clip lacks creating it instead of leaving that to the linked edit.

**Guards against.** Knobs and menus that jump when touched, or that change something other than what they show.

| Test | Group | What it checks |
| --- | --- | --- |
| `ControlReadDoesNotCreateMissingCCOrAllocateAutomation` | MIDIParamVectorTests | Control read does not create missing CC or allocate automation. |
| `ControlReadDistinguishesBaselineScalarAndAutomation` | MIDIParamVectorTests | Control read distinguishes baseline scalar and automation. |
| `ScalarReadsDoNotRequireAutomationOrAllocateCurveStorage` | ParameterControlValueTests | Scalar reads do not require automation or allocate curve storage. |
| `AutomatedControlReadsChoosePresetClipOrLiveValue` | ParameterControlValueTests | Automated control reads choose preset clip or live value. |
| `ClipEditPreservesCurveAndLiveInterpolationState` | ParameterControlValueTests | Clip edit preserves curve and live interpolation state. |
| `ClipEditRetainsUnclampedCurveOvershoot` | ParameterControlValueTests | Clip edit retains unclamped curve overshoot. |
| `PatchCableEditUsesSameScalarOperation` | ParameterControlValueTests | Patch cable edit uses same scalar operation. |
| `EditingInterfaceUpdatesTheLiveParameterWithReadOnlyInspection` | ParameterControlValueTests | Editing interface updates the live parameter with read only inspection. |
| `LiveParameterSerializationReportsTheWrittenValue` | ParameterControlValueTests | Live parameter serialization reports the written value. |
| `AControlOfAMissingRouteLeavesItToTheLinkedEdit` | TrackLinkTests | A control of a missing route leaves it to the linked edit. |
| `AnOwnerWithoutKnobParametersLeavesNoCollection` | TrackLinkTests | The knob indicator reads a lookup's collection, so an owner without knob parameters, e.g. a CV instrument, must clear the one a lookup for an earlier clip left on the shared stack. |
| `ARoutesKnobShowsTheStrengthPlayed` | TrackLinkTests | A route's control shows the strength rendering plays, which a curve raised past the range by its clip value exceeds. |
| `AFollowingControllerMovesTheCurveByItsOwnMovement` | TrackLinkTests | A controller following the value playing moves the clip value, and so the curve over it, by as much as it moved, so its pickup works from where it shows the parameter. |
| `AFollowingControllerSettingTheSameValueAgainChangesNothing` | TrackLinkTests | A controller following a curve pushed past the range sets the clip value under it from the curve's whole offset, so sending the same value again doesn't move it further. |
| `AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit` | TrackLinkTests | A MIDI clip's gold knob doesn't create a CC the clip lacks when Track Link is on, but leaves it to the linked edit, which creates it in every clip once all of them have room. Refused for memory, the edit leaves it in none, rather than in the edited clip only, which would then send and save it. |
| `EveryControlShowsWhatATurnEditsOrTheValuePlaying` | TrackLinkTests | Every control shows a parameter through getValueToShow(): the knob indicators, the automation editor, performance view and MIDI Follow. With a clip selected while another plays, that's the clip value a turn edits, not the last value its automation reached; with the clip playing its automation, the value playing; at a selected position, the automation's value there. |

### MIDI CC storage

**Intent.** A MIDI clip's CCs live in a sorted vector which relocates as CCs come and go. These tests check the keys
and that every CC stays bound to its clip value and automation as the vector moves.

**Detects.** Duplicate or out-of-order keys, including the internal ones above 127; a relocation leaving an AutoParam
bound to its old storage; a detached backup not surviving its owner's destruction.

**Guards against.** Use-after-free crashes and CCs swapping values after another CC is added or removed.

| Test | Group | What it checks |
| --- | --- | --- |
| `NewParameterUsesBoundPreset` | MIDIParamVectorTests | New parameter uses bound preset. |
| `AllKeysRemainUniqueAndSortedIncludingAbove127` | MIDIParamVectorTests | All keys remain unique and sorted including above 127. |
| `InsertionRelocationPreservesScalarAndAutomationBinding` | MIDIParamVectorTests | Insertion relocation preserves scalar and automation binding. |
| `DeletionRelocationRebindsSurvivingParameter` | MIDIParamVectorTests | Deletion relocation rebinds surviving parameter. |
| `RejectsOutOfRangeKeys` | MIDIParamVectorTests | Rejects out of range keys. |
| `DetachedBackupSurvivesPresetDestructionAndRebinding` | MIDIParamVectorTests | Detached backup survives preset destruction and rebinding. |
| `SaturatedBackupSurvivesOwnerDestructionAndRebinding` | MIDIParamVectorTests | Saturated backup survives owner destruction and rebinding. |
| `LayeredStringSurvivesLoadAndVectorRelocation` | MIDIParamVectorTests | Layered string survives load and vector relocation. |
| `AMidiCcLoadsAtItsClipValueSoItsFirstValueIsSent` | TrackLinkTests | Loading a MIDI clip leaves each CC at its clip value, not its curve's start, so the first value playback reaches differs and goes out: an external synth may still be at the clip value. |

### File strings

**Intent.** Each parameter is saved as one versioned string: the unclamped clip value, then each node's position
and offset. These tests round-trip those strings through the production writer and reader.

**Detects.** Values that don't survive a round trip, including saturated curves, wide values and packed node
offsets; nodes past the read limit or beyond node storage being kept; a malformed string changing the loaded value.

**Guards against.** Songs that load differently from how they were saved.

| Test | Group | What it checks |
| --- | --- | --- |
| `CopiedCurveIsWrittenAgainstADetachedClipValue` | AutoParamTests | Copied curve is written against a detached clip value. |
| `WritesEvaluatedValueAndAbsoluteNodes` | AutoParamTests | Writes evaluated value and absolute nodes. |
| `ReadsLegacyDecimalScalarAndRemovesExistingCurve` | AutoParamTests | Reads legacy decimal scalar and removes existing curve. |
| `LayeredStringRoundTripsSaturatedCurveAndScalar` | AutoParamTests | Layered string round trips saturated curve and scalar. |
| `LayeredStringUsesNarrowValuesUnlessTheyOverflow` | AutoParamTests | Layered string uses narrow values unless they overflow. |
| `LayeredStringReservesRoomForItsNodesAtOnce` | AutoParamTests | A curve's nodes are read into room reserved for all the string still holds, as the legacy reader does, rather than growing the curve as each is read. |
| `LayeredStringOfWideOffsetsKeepsOnlyItsNodes` | AutoParamTests | The room reserved is for the shortest encoding of a node. A curve of wide offsets, 25 characters a node, has fewer nodes than that, and gives the rest back: it would otherwise keep half as much again as its nodes use. |
| `LayeredStringCutShortKeepsOnlyTheNodesItRead` | AutoParamTests | A curve read up to a limit gives back the room reserved for the nodes past it. |
| `LayeredStringDropsNodesPastTheReadLimit` | AutoParamTests | Layered string drops nodes past the read limit. |
| `LayeredStringReadsNoNodesWhenAutomationIsNotRead` | AutoParamTests | Layered string reads no nodes when automation is not read. |
| `LayeredStringsReadHexDigitsInEitherCase` | AutoParamTests | The layered string's hex digits read in either case, as the format allows, and a character which isn't one is corrupt, leaving the parameter as it was, rather than read as some other value. |
| `MalformedLayeredStringDoesNotChangeLoadedValue` | AutoParamTests | Malformed layered string does not change loaded value. |
| `LayeredStringSurvivesCableLoadAndClone` | BoundParamDataTests | Layered string survives cable load and clone. |
| `LayeredStringRetainsValuesBeyondEndpointDifferences` | AutoParamTests | Layered string retains values beyond endpoint differences. |
| `PackedNodeOffsetsRoundTripAndSaturate` | AutoParamTests | Packed node offsets round trip and saturate. |
| `LayeredStringStopsAtOffsetsBeyondNodeStorage` | AutoParamTests | Layered string stops at offsets beyond node storage. |

### File readers

**Intent.** The JSON and XML parameter readers read parameter tables and skip what they don't know without losing
what follows.

**Detects.** A reader which consumes the next field after an empty table, an unknown field, a string containing braces
or quotes, a literal or a number such as `1.5`; route IDs which aren't canonical; full-width IDs read wrongly.

**Guards against.** Songs which silently lose parameters after a field another firmware version wrote.

| Test | Group | What it checks |
| --- | --- | --- |
| `JsonExpressionDataLoadsAutomationAndTheFollowingField` | ParamManagerTests | JSON expression data loads automation and the following field. |
| `EmptyJsonExpressionDataLeavesTheFollowingField` | ParamManagerTests | Empty JSON expression data leaves the following field. |
| `JsonParameterTablesReadValuesAndLeaveFollowingSibling` | ParameterIOTests | JSON parameter tables read values and leave following sibling. |
| `EmptyJsonParameterTableDoesNotConsumeNextValue` | ParameterIOTests | Empty JSON parameter table does not consume next value. |
| `UnknownJsonFieldsAreSkippedWithoutLosingNextParameter` | ParameterIOTests | Unknown JSON fields are skipped without losing next parameter. |
| `UnknownJsonValuesIgnoreBracesAndQuotesInStrings` | ParameterIOTests | Unknown JSON values ignore braces and quotes in strings. |
| `UnknownJsonLiteralsDoNotConsumeFollowingParameters` | ParameterIOTests | Unknown JSON literals do not consume following parameters. |
| `UnknownJsonNumbersDoNotConsumeFollowingParameters` | ParameterIOTests | An unknown field's number is skipped whole, in any form, not only as an integer. |
| `OnlyCanonicalRouteIdsAreValid` | ParameterIOTests | Only canonical route IDs are valid. |
| `ANestedJsonParameterValueIsSkippedWhole` | ParameterIOTests | A known parameter's value which is an object or array, as a later format might write, is skipped whole: read as a number, it would leave the reader inside it, losing the parameters and fields after it. |
| `ANestedJsonNamedParameterValueIsSkippedWhole` | ParameterIOTests | A table keyed by name, as a song's baselines are, skips a nested value whole too, keeping the fields after it. |
| `AJsonParameterValueOfAnotherTypeIsSkippedWhole` | ParameterIOTests | A value of another type than a table holds, e.g. a later format's string or a boolean, or one of an ID the table doesn't hold, is skipped whole, keeping the parameters and fields after it. A number with a fraction or exponent reads as its integer digits. |
| `ASongsJsonBaselineOfAnotherTypeIsSkippedWhole` | ParameterIOTests | A song's baselines which aren't integers are skipped whole, keeping the baselines and fields after them. |
| `ASongsJsonRouteBaselineOfAnotherTypeIsSkippedWhole` | ParameterIOTests | A song's route strengths and polarities which aren't of the type they're written as are skipped whole and give the route no baseline, keeping the routes and fields after them. |
| `ALayeredJsonParameterOfAnotherTypeIsSkippedWhole` | ParameterIOTests | A song's layered parameter which isn't a string is skipped whole, rather than read on to the next quote, into the parameters after it. |
| `XmlParameterTablesUseTheSameReaderAndPreserveSiblings` | ParameterIOTests | XML parameter tables use the same reader and preserve siblings. |

### Saving and loading

**Intent.** Saving runs the audio and MIDI routines, which can change parameters while the file is written. These
tests write songs and presets through the production writers while parameters change, and load them back.

**Detects.** A string written from a parameter which changed partway through; a CC written twice, or missed, when one
is added during the save; a route's polarity written from a different cable than its strength; a preset saving a
route's layered value rather than the strength heard; a depth route of a missing route lost; a curve the loader can't
hold silently shortened instead of failing the load.

**Guards against.** Saved files that don't match what was playing, and loads that lose data without saying so.

| Test | Group | What it checks |
| --- | --- | --- |
| `APresetSavesARoutesStrengthAsHeard` | ParameterSaveTests | A route's layered strength can exceed what rendering plays, e.g. after a shared baseline change. A preset saves, and records as its baseline, the strength heard. |
| `APresetRecordsADepthRouteOfARouteWithoutStrengthAtZero` | ParameterSaveTests | A preset loads a route controlling the depth of a route without strength as nothing, so the save records it at zero, as reloading the preset would give. |
| `ASongKeepsADepthRouteWhosePrimaryRouteIsMissing` | ParameterSaveTests | A route can lose its primary route, e.g. turned down to zero, while a route controlling its depth keeps automation. A song keeps the depth route under its primary route marked absent, which reloads as no route, taking no cable, so a clip with every other cable slot used keeps the curve too. |
| `MidiCurveEditedDuringSaveIsWrittenFromOneCopy` | ParameterSaveTests | MIDI curve edited during save is written from one copy. |
| `MidiCCAddedDuringSaveIsCreatedAndEachCCIsWrittenOnce` | ParameterSaveTests | MIDI CC added during save is created and each CC is written once. |
| `JsonMidiCCsAreWrittenAsReadableStrings` | ParameterSaveTests | JSON MIDI c cs are written as readable strings. |
| `ExpressionAutomationStartedDuringSaveIsWrittenFromOneCopy` | ParameterSaveTests | Expression automation started during save is written from one copy. |
| `LayeredStringIsWrittenFromOneCopyWhileTheParameterChanges` | ParameterSaveTests | Layered string is written from one copy while the parameter changes. |
| `ASongSavesARoutesPolarityWithItsStrength` | ParameterSaveTests | A route replaced while a song saves, e.g. by MIDI input the write runs, is saved as one cable: the polarity written is from the cable whose strength is. |
| `CopyingAParameterToWriteItAnnouncesNothing` | ParameterSaveTests | Copying a parameter to write it announces no change: the copy is the writer's alone, and an announcement would make every collection, e.g. of the clips playing while a song saves, resolve its render values again. The copy writes what the parameter would. |
| `LayeredStringReportsNodesItCouldNotHold` | ParameterSaveTests | Layered string reports nodes it could not hold. |
| `ACurveWithoutMemoryForItsNodesFailsTheLoad` | ParameterSaveTests | A curve which can't be held fully, without memory for its nodes, fails the song's load rather than loading without it: the fixed-parameter and patch-cable readers report the error, which the load returns once the file is read. |
| `UnreadableJsonStringsLeaveFollowingParametersReadable` | ParameterSaveTests | Unreadable JSON strings leave following parameters readable. |
| `UnreadableXmlStringsLeaveFollowingParametersReadable` | ParameterSaveTests | Unreadable XML strings leave following parameters readable. |

### Preset save rebasing

**Intent.** Saving a preset makes its values the new baseline. Other clips keep their offsets and relative curves, so
their values move with it.

**Detects.** The saved clip's values or curve changing; another clip losing a hidden overshoot; the baseline taken
from a value automation moved during the save; a song save changing a baseline.

**Guards against.** Other clips' sounds changing unexpectedly when a preset is saved.

| Test | Group | What it checks |
| --- | --- | --- |
| `SavingPresetRebasesClipsWithoutChangingScalarOrCurve` | AutoParamTests | Saving preset rebases clips without changing scalar or curve. |
| `PresetSaveWritesTheClipValueUnderTheAutomation` | AutoParamTests | A preset save writes an automated parameter's clip value, not the value its curve plays as the file is written, and records that value as its baseline. |
| `APresetSaveTakesAnAutomatedParametersClipValue` | TrackLinkTests | Saving a preset while a clip's automation plays makes the clip value under the curve the baseline, so another clip of the instrument keeps its value. |
| `APresetSaveTakesAnAutomatedRoutesClipStrength` | TrackLinkTests | The same for an automated route: the preset takes the route's clip strength, not the strength its curve plays. |
| `AMidiPresetSaveTakesAnAutomatedCcsClipValue` | TrackLinkTests | The same for a MIDI instrument's automated CC. |
| `SavingSongDoesNotCaptureOrChangePresetBaseline` | AutoParamTests | Saving song does not capture or change preset baseline. |
| `PresetSaveSnapshotIndexesMultipleParametersAndKeepsLastWrittenValue` | AutoParamTests | Preset save snapshot indexes multiple parameters and keeps last written value. |

### Song tempo

**Intent.** Tempo automation holds absolute tempos, and the clock can be set exactly by tap tempo. These tests check
the clock's limits, tempo undo and loading.

**Detects.** A negative tempo reaching the clock; undo or redo of coalesced tempo edits restoring the wrong value or
clock; reconciling a loaded tempo moving the saved value or nodes.

**Guards against.** The song playing at the wrong tempo after an undo or a load.

| Test | Group | What it checks |
| --- | --- | --- |
| `TempoClockClampsNegativeCurveWithoutDestroyingOffsets` | AutoParamTests | Tempo clock clamps negative curve without destroying offsets. |
| `TempoUndoAndRedoRestoreCoalescedScalarAndClockWithoutChangingCurve` | AutoParamTests | Tempo undo and redo restore coalesced scalar and clock without changing curve. |
| `ReconcilingLoadedTempoDoesNotShiftSavedScalarOrNodes` | AutoParamTests | Reconciling loaded tempo does not shift saved scalar or nodes. |

### Converting old files

**Intent.** Converting an old file's value converts an automated parameter's clip value together with its nodes.

**Detects.** A conversion which moves the curve but not the clip value under it, so removing the automation later
reveals the unconverted value.

**Guards against.** Old songs changing sound when their automation is deleted.

| Test | Group | What it checks |
| --- | --- | --- |
| `ShiftingAnAutomatedValueShiftsWhatRemovingTheAutomationLeaves` | ParamManagerTests | Converting an old song's automated value converts its clip value too, which removing the automation leaves. |
| `ShiftingAnAutomatedVolumeShiftsWhatRemovingTheAutomationLeaves` | ParamManagerTests | Shifting an automated volume shifts what removing the automation leaves. |
| `ConvertingAutomatedAftertouchConvertsWhatRemovingTheAutomationLeaves` | ParamManagerTests | Converting an old MIDI song's automated aftertouch to channel pressure converts its clip value too. |

### Track Link: linked edits

**Intent.** With Track Link on, an edit changes the shared baseline of every clip of the output, creating the route
or CC in clips which lack it.

**Detects.** A route created in some clips but not others; a full clip silently skipped; a route created with the
wrong polarity; a route a clip created on its own not following the edit; a recall or an unchanged value not
restoring a missing route; the active clip not hearing a route created or recoloured without its baseline moving.

**Guards against.** Clips of one track sounding different after a linked edit, or changing when you switch between
them.

| Test | Group | What it checks |
| --- | --- | --- |
| `LinkedEditCreatesTheRouteInEveryClip` | TrackLinkTests | Linked edit creates the route in every clip. |
| `ALinkedEditNeedingAFullClipsSlotChangesNothingButClearingNeedsNone` | TrackLinkTests | A linked edit which would need a slot in a clip with every route slot used fails before changing anything, as too many patch cables, so no clip gets the route alone and no undo is recorded; clearing the route needs no slot and succeeds. |
| `AnEditCreatingARouteInAFullClipShowsTooManyPatchCables` | TrackLinkTests | Without Track Link, a control's edit of a route its clip lacks creates it in the clip, which needs a free cable slot: with every slot used, the edit shows too many patch cables and creates nothing. |
| `ALinkedEditWithoutASharedStrengthSlotIsTooManyPatchCables` | TrackLinkTests | A linked edit giving a route a shared strength needs a slot in the sound's table, which other routes' nonzero strengths can fill: the edit is refused as too many patch cables, creating no route. |
| `AnUnchangedSharedValueRestoresARouteAClipLacks` | TrackLinkTests | An unchanged shared value restores a route a clip lacks. |
| `RestoringARouteAtAnUnchangedStrengthUpdatesTheActiveClip` | TrackLinkTests | A route created or recreated without its shared strength moving updates the active clip's sound, as deleting one does, so a held note hears it. |
| `RestoringAPolarityUpdatesTheActiveClip` | TrackLinkTests | Undo which gives a route back its polarity, with its strength unchanged, updates the active clip's sound. |
| `ARouteAClipCreatesFollowsTheBaselineOnlyWithTrackLink` | TrackLinkTests | Without Track Link, a route a clip creates, e.g. to show its automation lane, plays nothing until edited, as the clip without it did. With Track Link it follows the shared strength. |
| `RecallingALinkedRouteRestoresItAtItsFullStrength` | TrackLinkTests | A control recalling a linked route's shared strength, as a learned MIDI knob sent its position does, creates the route in every clip lacking it at the full strength, whichever clip it's sent to. |
| `ClearingARouteWithoutABaselineSlotNeedsNone` | TrackLinkTests | Clearing a route with no baseline slot changes nothing, so it needs no slot, even with every one in use. |
| `ARouteALinkedEditCreatesTakesTheMenusPolarityInEveryClip` | TrackLinkTests | A route a linked edit creates, e.g. setting its strength in the patch cable menu, takes the polarity the menu shows in every clip it's created in, so switching clips doesn't change the modulation. One a clip has keeps its own. |
| `ARouteALinkedEditCreatesTakesTheEditedRoutesPolarity` | TrackLinkTests | A linked edit of a route the edited clip has, e.g. its strength in the patch cable menu or a gold knob, gives the clips lacking it the edited route's polarity, whatever the default. |
| `TheFirstLinkedEditMovesARouteAClipCreatedOnItsOwn` | TrackLinkTests | A route a clip created on its own, before Track Link, is bound to a zero baseline. The first linked edit of it gives it a baseline slot and binds it there, so it moves with the edit, keeping its local offset. |
| `RecallingARouteGivesItTheEditedRoutesPolarity` | TrackLinkTests | A learned MIDI knob sent its current position recalls a route in every clip lacking it. The routes it recreates take the polarity of the receiving clip's route, as any linked edit's do. |
| `ALinkedEditRecreatesARouteWithItsBaselinesPolarity` | TrackLinkTests | A linked edit recreating a route without a polarity of its own to give it, e.g. from a gold knob, gives it its baseline's, as Reset would, rather than the default. |
| `AnArrangementRepeatStartsWhereTheLastOneEnded` | TrackLinkTests | A clip value pushed past the range by a linked edit, with automation lowering it in the repeat recorded into, carries into the next repeat as it plays: the whole value with the automation over it would play at the maximum. |
| `ASongSaveKeepsEachRoutesStrengthAndPolarityTogether` | TrackLinkTests | A linked edit made while the song's baselines are being written, between the strengths and the polarities, can't pair one route's old strength with its new polarity: both tags write one copy of the table. |
| `ReorderedBaselineFieldsKeepRoutePolarities` | TrackLinkTests | A song whose route polarities come before their strengths, as an edited or regenerated file can have, reads the same as one in the order the firmware writes. |
| `ALiveInputUpdatesOnlyItsOwnResolvedValue` | TrackLinkTests | A live input, e.g. a learned CC, changes one parameter. Only its own resolved render value changes, so other playing clips, which may be on other tracks, don't resolve all of theirs again. |
| `ALiveInputToARouteUpdatesOnlyItsOwnResolvedStrength` | TrackLinkTests | A live input to a route's strength updates only the strength its set resolved for that cable. |
| `MidiFollowShowsTheSharedBaselineWithTrackLink` | TrackLinkTests | With Track Link a control edits the shared baseline, which MIDI Follow shows during playback too, as the indicators do. |
| `AFailedLinkedEditShowsTheStrengthTheRouteHas` | TrackLinkTests | A linked edit which fails, here without a cable slot in a clip lacking the route, shows too many patch cables and leaves the strength as it was. The automation editor and the gold knobs show, and send MIDI feedback for, the strength the route has, not the one asked for. |
| `AnEditWhichDeletedARouteShowsZero` | TrackLinkTests | An edit turning an unlinked route down to zero deletes it, moving another cable into its slot. During playback its knob position is zero, not the value the automated cable now in its slot plays. |
| `DeletingArrangerTimeKeepsTheStepBeforeTheCut` | TrackLinkTests | Deleting arranger time after the song's last automation step but one leaves that step alone. It holds its value over the passage before the cut: deleting it too would expose the song value under it. |
| `AnUnreadableMidiValueLeavesItsCcAlone` | TrackLinkTests | A MIDI CC string this firmware doesn't read leaves the CC as it was, including the value its automation plays. |
| `NudgingAStepOverTheLoopEndOntoTheOtherKeepsItsValue` | TrackLinkTests | Nudging a step over the loop's end onto the only other step leaves a single step holding the nudged value, rather than an empty curve exposing the clip value under it. |
| `AnOlderSongsCcIsSentOnTheFirstPlay` | TrackLinkTests | A CC read from a song saved before layers is sent on the first playback after loading, as one read from the current format is, even where its first value is unchanged: what an external synth last received is unknown. |
| `ASongSaveKeepsEachBaselineSlotsRoute` | TrackLinkTests | Linked edits sent while a song is written can't give a cleared route's baseline slot to another route before the song writes it: they wait, and the song saves each route with its own strength. |
| `MidiFollowShowsAClipNotPlayingAtItsClipValue` | TrackLinkTests | While another clip plays, a selected clip which isn't playing shows, and takes, its clip value, not the value its curve last played. |
| `ASongSaveKeepsARoutesStrengthAndPolarityAsTheyWere` | TrackLinkTests | A linked edit sent while a song is written, which would change a route's strength and its baseline's polarity, leaves the song saving both as they were. It applies once the song is written. |
| `DeletingArrangerTimeOverEveryStepKeepsTheValueAfterTheCut` | TrackLinkTests | Deleting arranger time over every automation step keeps one, holding the value the passage after the cut played, rather than leaving the song value under the curve. |
| `DeletingArrangerTimeThroughTheLastStepKeepsTheValueAfterTheCut` | TrackLinkTests | Deleting arranger time through the song's last automation step, with an earlier one left, keeps both passages: the one before the cut plays the earlier step, and the one after it the step which was cut, now at the cut point. What plays before the first step, which is the last step's value, stays too. |
| `RecordingAutomationLeavesOtherCollectionsResolved` | TrackLinkTests | Recording a knob turn into an automated parameter inserts and deletes nodes on every event. A node edit leaves the curve's current offset alone, so it changes no value: only the recorded parameter's resolved value moves, and the other collections of the song keep theirs, rather than every clip resolving all its values again on each event. |
| `AHeldRampFollowsTheCurveThroughEditsWithoutAllocating` | TrackLinkTests | An interpolating parameter played through ParamSet::tickSamples(), the path rendering uses, holds its ramp in the collection: each tick adds the step to the resolved render value. It follows the arithmetic the curve defines through a control's edit of the clip value and a linked edit of the baseline made mid-ramp, and no tick allocates: the step array came with the automation. |
| `AVerifyBuildCatchesAHeldRampSteppingOffItsCurve` | TrackLinkTests | A build which verifies render reads leaves a held ramp held, so nothing resolves it from its layers. Each tick's check is then all that covers it, and it compares the step the collection holds with the curve's: a ramp advancing by another step is counted as a mismatch. |
| `ACloneOfAnAutomatedSetTicksWithoutAllocating` | TrackLinkTests | A clone of an automated collection gets a step array of its own with the automation it copies, so its first tick doesn't allocate either. |
| `ARampWithoutAStepArrayPlaysWithoutAllocating` | TrackLinkTests | A collection whose parameter became automated without the hooks that allocate its step array plays its ramp from the curve, with the same values, and no tick allocates the array. |
| `ANodeEventLeavesTheBaselineUnread` | TrackLinkTests | Playback's node events work from the base the curve was last evaluated against while that's current, as its ticks do, so a playing curve doesn't read its clip value's baseline, which is in SDRAM, at every node. A baseline change is announced, which is when the curve takes it up. |
| `ADeletedRoutesSlotLetsGoOfItsBaseline` | TrackLinkTests | Deleting a route leaves a slot past the set's cables, holding the deleted cable or a copy of the one moved out of it. Its clip value lets go of the baseline it followed, which its output can free, and the route left still plays its strength. |
| `ALinkedEditOfAFixedParameterBindsNoBoundClip` | TrackLinkTests | A linked edit of a fixed parameter changes the shared baseline, which every clip bound to it follows. It binds no manager which is bound already: binding walks every parameter and route of a manager, and a knob turn or a controller makes a linked edit on every detent or CC. A route's edit still binds, as a route a clip created on its own follows a zero baseline until its baseline slot exists. |
| `DeletingArrangerTimeKeepsARampRunningIntoTheCut` | TrackLinkTests | A ramp running into deleted arranger time, or across it, keeps playing the passage before the cut as it did, and the passage after the cut plays what it played before. Song volume ramps from 0 at tick 0. Ticks 16 to 31 go. |
| `DeletingArrangerTimeKeepsBothPassagesAsTheyPlayed` | TrackLinkTests | Deleting arranger time keeps both passages it leaves as they played: every tick before the cut, and every tick after it, moved back by the time deleted. Over curves of steps and ramps, with nodes on, inside and either side of the cut's edges, ramps running into, out of and across it, flat ramps, a passage before the first node holding a ramp's or the last node's value, and every node cut. A tick may round by one where a node now splits a ramp. The cut adds at most two nodes. Without memory, the curve still moves with the clips: from the first node after the cut on, it plays as it did, as it does before its first node and after its last, and where nodes are cut and nodes follow the cut, the passage before the cut plays as it did too. |
| `DeletingArrangerTimeAddsNoNodeItDoesntNeed` | TrackLinkTests | A cut adds a node only where the curve would otherwise change. Ending on a node, the cut makes that node a step, rather than adding another before it to end the passage there; a curve holding still across a cut with no node in it, or a cut within the passage before the first node, needs no node at all, nor memory. |
| `MidiInputHandledAfterASongSaveIsRecordedForUndo` | TrackLinkTests | Input handled once a song is written is handled under the save screen, which is still the current UI. The action logger makes no action from a UI which isn't the root, so it's told the input waited for the write: its edits are recorded, and undo takes them back. |
| `MidiInputPastWhatASongSaveKeepsIsDroppedAndReported` | TrackLinkTests | A song's write keeps 1,024 messages for after it. Past that, later ones are dropped and an error shown once it's written: the ones kept are handled in order. A relative controller is turned back and forth against the ends of the filter's range, where the order of its steps decides where it ends. So the filter ends where the first 1,024 leave it sent in order outside a write, which isn't where they leave it backwards, or where all 1,100 do. |
| `ARouteTheClipLacksShowsTheValueATurnEdits` | TrackLinkTests | A route the clip lacks shows the value a turn of it edits, here the shared strength, with or without a position. |
| `ShowingARouteTheClipLacksLeavesItsSlotFree` | TrackLinkTests | Looking a route up to show it creates nothing. A cleared route the editor shows doesn't take back the slot its clear freed in a full patch cable set, so a replacement route still fits. Only an edit creates a route. |
| `ARecordingClipsEditIsntMadeAgainOnceTheSongIsWritten` | TrackLinkTests | One relative CC is learned to two synths. The first's clip records, so its edit is made as the CC arrives during a song's write; the second's waits and is made once the song is written. Each is made once: handling the message again for the second mustn't reach the first, which would move it another step. |
| `AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers` | TrackLinkTests | A clip added to the arrangement while its song is written, e.g. the clone arrangement recording makes when a learned edit arrives, leaves the clips already there at the positions their instances were written with. |
| `ACCLearnedToACommandIsntOfferedToParameters` | TrackLinkTests | A CC learned to a command is the command's, as the firmware looks its commands up before its parameters (PlaybackHandler::midiCCReceived()). So a knob learned to the same CC isn't turned, and nothing waits for a song's write. The command here is a clip's mute, and the CC's value zero, which the firmware uses up and does nothing on: the tests don't link what a command does. |
| `AnMPEMemberChannelsCCIsntOfferedToLearnedParameters` | TrackLinkTests | A CC on an MPE member channel is per-note expression: the firmware keeps it as the channel's value for the next note, and offers it to no learned knob, so nothing waits for a song's write either. |
| `PitchBendLearnedToAParameterWaitsForASongWrite` | TrackLinkTests | Pitch bend learned to a parameter sets it (PlaybackHandler::pitchBendReceived()). While a song is written the edit waits, and is made once the song is written. |
| `APitchBendARecordingClipTookIsntMadeAgainOnceTheSongIsWritten` | TrackLinkTests | Pitch bend is learned to two synths. The first's clip records, so its edit is made as the bend arrives during a song's write; the second's waits. Handling the bend again for the second mustn't reach the first: a CC has moved the first's parameter since, and the bend made again would put it back. |

### Track Link: undo and redo

**Intent.** Each linked edit records which clips had the route, and its polarity there, so undo and redo restore
exactly that. Undo and redo reserve what they need before changing anything.

**Detects.** Undo leaving routes in backups, or giving a route to a clip which lacked it; polarities lost through a
delete and recreate; undo failing in a full clip, or after its baseline slot was reused; an undo or redo which runs
out of memory or slots partway, and then reports success, or discards the earlier history.

**Guards against.** Undo that changes the wrong clips, and the most damaging class of bug found in review: an undo
which fails after the action has left the history, which made the logger discard every earlier action.

| Test | Group | What it checks |
| --- | --- | --- |
| `UndoingLinkedEditsLeavesNoRoutesInBackups` | TrackLinkTests | Undoing linked edits leaves no routes in backups. |
| `EachUndoAndRedoRestoresThePolaritiesItsDeletionLeft` | TrackLinkTests | Each undo and redo restores the polarities its deletion left. |
| `UndoingALinkedClearRestoresTheDeletedPolarities` | TrackLinkTests | Undoing a linked clear restores the deleted polarities. |
| `UndoingALinkedClearDoesntGiveTheRouteToAClipWhichLackedIt` | TrackLinkTests | Undo recreates a cleared route only where it was, so a clip which lacked it doesn't gain it. |
| `UndoingALinkedClearSucceedsWhenAClipWhichLackedTheRouteIsFull` | TrackLinkTests | A full clip which lacked a cleared route doesn't stop the undo, which would discard the history. |
| `RestoringAMissingRouteAtAnUnchangedStrengthIsUndoable` | TrackLinkTests | Reapplying the shared strength, as a sound template does, restores a route a clip lacks; undo removes it again. |
| `UndoingALinkedClearAfterItsBaselineSlotWasReused` | TrackLinkTests | Later edits which reuse a cleared route's baseline slot don't stop undoing the clear, which reclaims a slot and recreates the route only where it was. |
| `UndoingAStrengthChangeThroughZeroRestoresPolarities` | TrackLinkTests | A strength turned through zero deletes and recreates the routes in one action; undo restores their polarities. |
| `RedoAfterAnUndoWithoutMemoryForASnapshotRestoresTheRoute` | TrackLinkTests | When undo can't take a snapshot of the routes, the strength and the routes go back together, so redo restores the route along with its strength. |
| `UndoingAnActionWhichSwappedRoutesInAFullClip` | TrackLinkTests | Undoing an action which cleared routes and added others in a full clip frees the added routes' slots before restoring the cleared ones, so neither undo nor redo runs out of room. |
| `UndoingALinkedClearRebindsARouteWhichKeptItsOffset` | TrackLinkTests | A route which kept a local offset through a linked clear follows the baseline slot undo reclaims for it. |
| `UndoWithoutMemoryForANoteStillDeletesACreatedRoute` | TrackLinkTests | Undo without memory to note the routes for redo still deletes a route the edit created. |
| `UndoingARouteSwapWithAFullBaselineTable` | TrackLinkTests | Undoing an action which swapped routes with every baseline slot in use frees the slot of a route the action added before restoring one it cleared. |
| `UndoingALinkedEditAfterAFailedBindRestoresTheClipValue` | TrackLinkTests | A linked edit after a bind failed for memory binds the clips first, capturing the baseline it replaces from their value, so undo restores that, not the zero an unbound baseline reads. |
| `UndoingARecreatedRouteWithoutMemoryRemovesItOrFails` | TrackLinkTests | Undo which removes a route a linked edit recreated in a clip either does so or fails, changing nothing: never succeeds leaving the route, without memory to rebuild that clip's patching. |
| `UndoingTwoLinkedClearsWithoutMemoryRestoresBothOrNeither` | TrackLinkTests | Undoing an action which cleared two linked routes restores both or, without memory for some clip's patching, neither: the reservation made before the first change reverts holds for every change of the action. |
| `AnUndoRefusedForMemoryKeepsTheHistory` | TrackLinkTests | An undo without memory for the patching its edits rebuild is refused before anything changes, leaving it and the earlier edits to undo once there's memory, and nothing to redo. |
| `ABackedUpManagersCollectionsCountAsPresentForUndo` | TrackLinkTests | Undo and redo reserve patching for a row's parameters held in the song's backed-up managers, e.g. a deleted kit clip's rows', which redoing the clip's creation gives back to the rows before the action's later records revert. |
| `AConsequenceHearsItsActionFinishRevertingInEachDirection` | TrackLinkTests | State derived from several consequences, e.g. the tempo clock from the tempo's value and curve, updates once all of them have reverted, in either direction, wherever its own consequence is in the action. |
| `UndoingALinkedClearWithoutASlotForTheRouteIsRefused` | TrackLinkTests | Undoing a linked clear needs a free cable slot for the route in each clip it restores it to. A clip whose slots a preset save has filled since refuses the undo, showing too many patch cables, and keeping the action and the earlier history. |
| `UndoingALinkedClearWithoutARouteSnapshotOrASlotIsRefused` | TrackLinkTests | A linked clear without memory for its route snapshot is undone by setting the value as a linked edit does, which needs a free slot in each clip lacking the route. One a preset save has filled since refuses the undo, showing too many patch cables, and keeping the action and the earlier history. |
| `UndoingALinkedClearWithoutASharedStrengthSlotIsRefused` | TrackLinkTests | Undoing a linked clear restores the route's shared strength, which needs a slot in the owner's table. One a preset save has filled with other routes' nonzero strengths refuses the undo, showing too many patch cables, and keeping the action and the earlier history. |
| `UndoingARouteSwapCountsTheSlotAnUnsnapshottedClearFrees` | TrackLinkTests | An action which cleared a route and added another in a full clip, the second without memory for its route snapshot, is undone by clearing the added route first. Undo counts the slot that frees for the route it restores. |
| `UndoingALinkedEditRestoresTheBaselinePolarity` | TrackLinkTests | Undoing the linked edit gives the baseline back the polarity the preset saved, which a reset recreating the route gives it. |
| `UndoingAnEditWhichDeletedARouteRestoresItsPolarity` | TrackLinkTests | Turning an unlinked route with a zero baseline down to zero deletes it. Undo recreates it with the polarity it had, not its source's default. |
| `UndoingAStrengthEditLeavesAPolaritySavedSince` | TrackLinkTests | A linked strength edit which leaves the baseline's polarity as it is doesn't restore it on undo, so undo leaves the polarity a later preset save gave it, which a reset recreating the route uses. |
| `RedoWithoutARouteSnapshotGivesCreatedRoutesTheChosenPolarity` | TrackLinkTests | Undo without memory to note the routes for redo leaves redo creating the route wherever it's missing. Redo gives the baseline back the polarity the edit chose first, so the routes it creates take it. |
| `UndoingAnArrangerInsertRestoresTheFadeItStretched` | TrackLinkTests | Undoing an insert of arranger time moves the nodes after it back, so a fade the insert stretched plays as before. Cutting the time out instead would keep the stretched fade before the cut. |

### Track Link: memory and capacity

**Intent.** A linked edit, clear or recall changes every clip or none. These tests fail allocations at each point
and check the result.

**Detects.** A route left at zero strength in one clip's last slot; one clip's patching rebuilt and another's not;
a linked MIDI edit that runs out of memory clearing the redo history.

**Guards against.** Clips left inconsistent, or patch cable slots used up by invisible routes, after running low on
memory.

| Test | Group | What it checks |
| --- | --- | --- |
| `ALinkedMidiEditWithoutMemoryKeepsTheRedoHistory` | TrackLinkTests | A linked MIDI edit without memory for a clip's CC changes nothing, including the redo history. |
| `ALinkedEditWithoutMemoryToPatchARouteKeepsEachClipsPatching` | TrackLinkTests | Creating a route rebuilds a clip's patching. Without memory for that, the clip keeps the patching it had and the linked edit fails, rather than one clip silently losing its modulation. |
| `ClearingARouteWithoutMemoryKeepsOtherRoutes` | TrackLinkTests | Clearing a linked route without memory to rebuild a clip's patching keeps that clip's cables as they were, rather than deleting another. |
| `RecallingARouteWithoutMemoryCreatesItInNoClip` | TrackLinkTests | Recalling a linked route without memory for some clip's patching creates it in none. |
| `DeletingCablesWithReservedPatchingCantFail` | TrackLinkTests | A sound template deletes cables in a loop which retries from the start after each. Without memory to rebuild the patching a deletion fails, leaving the cable, so the template reserves that memory first: held, every deletion succeeds even with no memory left. |
| `ALinkedClearWithoutMemoryDeletesTheRouteEverywhereOrNowhere` | TrackLinkTests | A linked clear deletes the route from every clip it leaves without effect, or, without memory to rebuild their patching, changes nothing: never leaves a clip's slot taken by a route at zero strength. |
| `ARecordedEditWithoutMemoryForItsAutomationSetsTheClipsValue` | TrackLinkTests | A knob turned while its clip records, without memory for the automation's nodes, sets the clip's value instead. So the turn is heard, in that clip only, with Track Link on or off. |

### Track Link: preset saves and loading

**Intent.** A preset save rebases every clip and backup sharing the sound, creating saved routes and CCs where
they're missing and clearing unsaved ones.

**Detects.** A save that doesn't fit a full clip although its clears would free the room; created routes with the
wrong polarity; backups keeping removed routes; a save without memory changing some baselines and not others;
baselines which can't be held not failing the load.

**Guards against.** A preset save that leaves clips or backed-up kit rows out of step with the saved sound.

| Test | Group | What it checks |
| --- | --- | --- |
| `SavingAPresetWithoutARouteRemovesItFromBackups` | TrackLinkTests | A preset saved without a route clears its shared strength, which removes the route from backups too. |
| `SavingAPresetWhichReplacesARouteFitsAFullClip` | TrackLinkTests | A preset which replaces one route with another needs no extra slot in a full clip: the old route goes first. |
| `SavingAPresetWhoseRouteAFullClipLacksIsTooManyPatchCables` | TrackLinkTests | A preset save gives every clip the routes the preset has, each needing a cable slot. A clip lacking one, with every slot used, refuses the save as too many patch cables, before any clip or baseline changes. |
| `SavingAPresetWhichZeroesARouteAndAddsAnotherFitsAFullClip` | TrackLinkTests | A preset which saves a route at zero and adds a replacement needs no extra slot in a full clip. |
| `SavingARouteAtItsUnchangedStrengthGivesItToAClipWhichLacksIt` | TrackLinkTests | A preset saving a route at its unchanged shared strength still gives it to a clip which lacks it. |
| `AMidiPresetSaveWithoutMemoryChangesNoBaseline` | TrackLinkTests | A MIDI preset save allocates the CCs other clips lack before changing any baseline, so running out of memory leaves every baseline as it was. |
| `AMidiPresetSaveWithoutMemoryForACcGivesItToNoClip` | TrackLinkTests | A MIDI preset save which can't give every clip lacking a CC the CC, without memory, gives it to none. |
| `AMidiPresetSaveOfSeveralCcsWithoutMemoryGivesAClipNone` | TrackLinkTests | A MIDI preset save of several CCs makes room for all of them in every clip lacking them before creating any, so without memory for the last, a clip gains none. |
| `SavingAPresetGivesACreatedRouteTheSavedPolarity` | TrackLinkTests | A preset save gives clips lacking a saved route the polarity written to the file, even if an edit during the write changed the saved clip's route. |
| `SavingAnInheritedMidiCCGivesItToClipsLackingIt` | TrackLinkTests | A preset saving a CC the clip lacks, at the output's baseline, gives it to every clip lacking it. |
| `SavingAPresetWithoutMemoryForPatchingChangesNothing` | TrackLinkTests | A preset save without memory for a clip's patching changes no baseline, so no clip plays part of the preset. |
| `LoadingSynthBaselinesWithoutMemoryFails` | TrackLinkTests | A song's synth baselines which can't be held fail the load, rather than loading as zero. |
| `ASongKeepsThePolarityOfEachRoutesBaseline` | TrackLinkTests | A song saves each route baseline's polarity, so after reloading it Reset recreates a route every clip lost with the polarity the preset saved, as before. |

### Track Link: depth routes and dormant curves

**Intent.** A route controlling the depth of another can't play while the route it controls is missing, e.g. after a
linked clear. Its curve still belongs to the clip, and these tests check it survives and comes back.

**Detects.** A dormant curve dropped by a song save, a clip duplicate or a clip doubling; shifted twice; or, when its
route is restored during playback, playing the wrong value until its next node, or taken up from the wrong position.

**Guards against.** Modulation depth automation silently lost or out of time after clearing and restoring a route.

| Test | Group | What it checks |
| --- | --- | --- |
| `ARouteClearedDuringASongSaveKeepsItsDepthRoutes` | TrackLinkTests | A route cleared while a song saves, e.g. by MIDI input the write runs, is saved as a route the clip lost, so the routes controlling its depth keep their curves when the song loads. |
| `DuplicatingAClipKeepsTheDepthCurveOfAClearedRoute` | TrackLinkTests | Duplicating a clip copies the curve of every route, including one controlling the depth of a route a linked clear removed, which patching can't use until the route returns. |
| `ADepthRouteDeletedDuringASongSaveIsntSaved` | TrackLinkTests | A route controlling another's depth which is deleted while a song saves, e.g. by MIDI input the write runs, isn't saved: written from what was taken before, it would load without its curve. |
| `DoublingAClipRepeatsTheDepthCurveOfAClearedRoute` | TrackLinkTests | Doubling a clip repeats the curve of every route, including one controlling the depth of a route a linked clear removed, which patching can't use until the route returns. |
| `RestoringARouteDuringPlaybackPlaysItsDepthAutomation` | TrackLinkTests | Restoring a route during playback has playback follow the automation of the routes controlling its depth from the next tick: their next node can come before the event playback expected next. |
| `RestoringARouteDuringPlaybackTakesItsDepthUpFromThePlayPosition` | TrackLinkTests | Restoring a route during playback takes its depth curve up from where playback is, as starting playback does, so a node it passed while the route was gone plays at once, not only from the next node. |
| `ShiftingAClipMovesARestoredDormantCurveOnce` | TrackLinkTests | A curve patching can't use now, which undoing the deletion of the clip's automation flags as automated, is shifted with the clip once, by the flagged cables' pass, not again as a dormant curve. |
| `RestoringARouteBetweenEventsTakesItsDepthUpFromTheLivePosition` | TrackLinkTests | Restoring a route during playback takes its depth curve up from the live play position, which can be past the last event the clip processed, so a node passed since then plays at once. |
| `MidiFollowTracksTheValuePlayingDuringPlayback` | TrackLinkTests | MIDI Follow shows what the mod-encoder indicators do. During playback without Track Link that's an automated parameter's value playing, so a controller ring or motorised fader follows the automation. |
| `ALinkedEditDuringASongSaveKeepsClipsSavedTogether` | TrackLinkTests | A linked edit sent while a song is written, between two clips' writes, leaves both clips saved at the same offset from the baseline, as they have in the song: it waits for the write, so the song writes the baseline, and each clip against it, as at the start. |
| `ALinkedClearDuringASongSaveKeepsTheRouteInEveryClip` | TrackLinkTests | A linked clear sent while a song is written waits for the write to finish, so a clip written after it still has the route, saved with the strength every other clip has. The clear then applies. |
| `MidiInputDuringASongSaveEndsAsAfterIt` | TrackLinkTests | MIDI input which would edit a parameter waits while a song is written, and is handled once it's written as if it had just arrived. So it changes nothing the song saves while it's written, and ends as the same input sent after the write: the same strengths, routes, polarities and errors. The knobs are learned and handled by the firmware. The scenarios are the ones which held edits once got wrong: relative steps, an absolute controller moved away and back, route edits which free and take baseline slots, a swept control, a repeated CC recalling a route, the polarity of a route created from the clip the knobs edit or after a clear, a retried route, repeated clears, and a relative turn refused at the route limit. |
| `AClearSentDuringASongSaveAfterAFailedBindRemovesTheRoute` | TrackLinkTests | A linked clear sent while a song is written, of a route whose baseline a failed bind left uncaptured, removes the route once the song is written, as it does outside a write: handled then, it binds first, capturing the baseline. |
| `ALinkedEditReachingTheSetterDuringASongSaveIsRefused` | TrackLinkTests | Only MIDI input edits parameters while a song is written, and it waits. Were another edit to reach the linked setter, it would be refused rather than split the clips written before and after it. |
| `AnEditRecordingAutomationDuringASongSaveAppliesAtOnce` | TrackLinkTests | An edit recording automation into a clip doesn't wait for a song's write: it stays in that clip, which writes it from a copy taken before its first write, and records at the position it's made. A clip not recording waits. |
| `AControllerRecordedDuringASongSaveKeepsItsTicks` | TrackLinkTests | A controller swept while its clip records during a song's write records each value at the tick it arrived, as it does outside a write: the recording doesn't wait. |
| `AnEditRecordedDuringASongSaveHasUndo` | TrackLinkTests | An edit which records as its CC arrives during a song's write, under the save screen, has an undo record as it has outside a save. Only while the message is handled: an action asked for after it, under the save screen, is refused. |

### Automation editor writes

**Intent.** Region writes from the automation editor, recording, pasting and trimming, through the production
`ParamCollection::setRegionValue()` the editor calls.

**Detects.** A write which deletes a route and moves another cable under the value; a value past the range clamped
by a hold or paste; pasting over every node losing the current value; trimming to one node losing the value.

**Guards against.** Automation edits that change other routes, or lose a value's hidden part.

| Test | Group | What it checks |
| --- | --- | --- |
| `AFullLoopEditOfAnAutomatedRouteAutomatesItAndLeavesOtherRoutes` | TrackLinkTests | A full-loop edit of an automated route whose clip value is zero sets its automation over the whole loop, leaving its clip value as it was, and the route and the other routes with it. |
| `WritingZeroOverTheWholeLoopAutomatesTheRoute` | TrackLinkTests | Zero written over the whole loop of an unautomated route automates it at zero, leaving its clip value as it was, so the route stays. |
| `RecordingIntoAShortLoopLeavesOtherRoutes` | TrackLinkTests | Recording live into a loop shorter than the recorder's clearing window replaces its automation. The value goes in place before the deletion is notified, so a route left without effect can't move another cable under it. |
| `PastingACurvePastTheRangeKeepsItsShape` | TrackLinkTests | A curve past a parameter's range, e.g. a sweep reaching the maximum after its clip value was raised, keeps its shape through copy and paste into a clip with the same clip value. |
| `HoldingARegionKeepsItsValuePastTheRange` | TrackLinkTests | Editing an automation pad re-creates the nodes either side of it. Each keeps the whole of its value, so lowering a clip value which had taken them past the parameter's range brings them back as they were. |
| `HoldingARegionKeepsTheLiveValuePastTheRange` | TrackLinkTests | Holding the region the live value comes from gives the live value the node's whole offset too, so playback keeps matching the stored step when the clip value comes back down. |
| `TrimmingACurveToOneNodeKeepsItsValue` | TrackLinkTests | Shortening a clip past all but one of a curve's nodes deletes the curve. The value playing stays, as the clip value, rather than the clip value from before the curve taking over. |
| `PastingOverEveryNodeKeepsTheCurrentValue` | TrackLinkTests | Pasting over every node of a curve frees the nodes, which hold the curve's current value. The value is kept, so a curve pasted back onto itself plays as it did. |

### Sound templates

**Intent.** A sound template adds its routes to every linked clip, which all need room for them.

**Detects.** A template applied half-way because one clip, or the table of shared strengths, is full, or without
memory to rebuild another clip's patching; one refused for a full clip reported as out of memory.

| Test | Group | What it checks |
| --- | --- | --- |
| `TemplateRoutesMustAllFitInEveryLinkedClip` | TrackLinkTests | A sound template adds its routes through linked edits, after deleting the edited clip's cables. They're checked together before it changes anything: a clip with room for one of them but not both stops the template, rather than the edited clip losing its cables without getting the new ones. The edited clip, emptied first, needs no room. |
| `TemplateRoutesMustAllHaveSharedStrengthSlots` | TrackLinkTests | A template's routes need slots in the sound's table of shared strengths too, which deleting the edited clip's cables doesn't free: without one for each, the template stops before changing anything. |
| `SampleTemplateFitCountsTheRoutesALateBindCaptures` | TrackLinkTests | With Track Link, the Sample template checks its velocity-to-volume route fits the sound's shared strengths before changing anything. A bind which failed for memory leaves the baselines to be captured by the first edit, filling the table with the clip's routes, so the check must capture them first, or the template deletes every local route and then fails to add its own. |
| `ATemplateAddingNoRoutesBindsTheBaselinesItsEditsNeed` | TrackLinkTests | A template adding no routes, as MPE, still sets parameters through Track Link. Its check binds every clip to the baselines, which a bind that failed for memory left to capture, so without the memory the template is refused before it changes anything, rather than switching envelope modes and then failing its parameter edits. |
| `ATemplateChangingNoCableNeedsNoPatchingMemory` | TrackLinkTests | A template which changes none of the edited clip's cables, e.g. MPE on a sound without the cables it drops, only sets values, so needs no memory to rebuild its patching. One which drops a cable does. |
| `ATemplateWithoutCableSlotsShowsTooManyPatchCables` | TrackLinkTests | The ADSR template adds the expression cables a sound lacks, each needing a free cable slot. On a clip with every slot used by other routes it shows too many patch cables and changes nothing, with Track Link off as on. |
| `ATemplateWhoseCablesAreAllThereNeedsNoPatchingMemory` | TrackLinkTests | The ADSR template adds the expression cables a sound lacks. On one with both, it changes no cable, so needs no memory to rebuild patching. |
| `ASampleTemplateReservesThePatchingOfEveryClip` | TrackLinkTests | The sample and DX7 templates change the sound's oscillators and filters, so every clip sharing it rebuilds its patching. Without memory for another clip's rebuild, with Track Link off as on, the template is refused before changing anything, rather than applying and leaving that clip without its patching. |

### Reset Param Values

**Intent.** Reset restores the clip-value layer to its baselines, in one undoable action, recreating missing
baseline routes and deleting new empty ones.

**Detects.** A reset without memory changing some values; resetting to baselines which may hold edits, taken after a
bind failed; undo or redo of a reset which fails partway, or needs a cable slot it doesn't have.

**Guards against.** Reset leaving a clip half reset, keeping an edit as its "baseline", or breaking undo history.

| Test | Group | What it checks |
| --- | --- | --- |
| `RedoingAResetRecreatesARouteAtItsBaseline` | TrackLinkTests | Resetting a clip's values recreates a route it lacks at the shared strength; undo deletes it and redo recreates it at that strength again. |
| `ResettingWithoutMemoryForTheBaselinesChangesNothing` | TrackLinkTests | Resetting a sound's values to baselines it has no memory to hold fails, changing nothing, rather than resetting each value to the zero an unheld baseline reads as. |
| `ResettingToBaselinesTakenLateIsRefused` | TrackLinkTests | Baselines taken after a bind failed for memory, e.g. setting up a new song, may be values edited since. Resetting to them would keep the edits, so the reset is refused instead. |
| `ACloneTakesWhetherItsBaselinesMayBeLate` | TrackLinkTests | A clone of an output, e.g. one an audio overdub creates, takes the other's baselines with whether they may be late, and marks them late when it can't hold them. |
| `APresetSaveAllowsResettingToBaselinesTakenLate` | TrackLinkTests | A preset save sets every baseline to a value saved, so the baselines are no longer late and Reset works again. |
| `UndoingAResetWithoutMemoryRemovesTheRouteOrFails` | TrackLinkTests | Undoing a reset which recreated a route deletes it again or, without memory to rebuild the clip's patching, fails and says so: never succeeds leaving the route at its full strength. |
| `UndoingAResetWithoutMemoryRestoresADeletedRouteOrFails` | TrackLinkTests | Undoing a reset which deleted a clip's own route, with no shared strength, restores it, or without memory to rebuild the clip's patching fails and says so: never succeeds leaving the route gone. |
| `UndoingAResetWithoutASlotForADeletedRouteIsRefused` | TrackLinkTests | Undoing a reset which deleted a clip's own route needs a free cable slot to restore it, which, e.g., a preset save may have filled since. Without one the undo is refused, showing too many patch cables, and keeping the history, rather than succeeding without the route. |
| `UndoingAResetWhichExchangedRoutesInAFullClip` | TrackLinkTests | A reset of a full clip which exchanges its own route for a shared one it lacked can be undone and redone: undo deletes the shared route first, freeing the slot the clip's route returns to, and redo deletes the clip's route again, by restoring its snapshot, before recreating the shared one. |
| `RedoingAResetWithoutMemoryDeletesTheRouteOrFails` | TrackLinkTests | Redoing a reset which deleted a clip's own route restores the route's empty snapshot, which deletes it again, or without memory to rebuild the clip's patching fails and says so: never succeeds leaving the route in place. |
| `RedoingAResetWithoutASlotForTheRouteIsRefused` | TrackLinkTests | Redoing a reset which recreated a route needs a free cable slot for it, which, e.g., a preset save may have filled since. Without one the redo is refused, showing too many patch cables, and keeping it and the earlier history. |
| `ResetRecreatesARouteWithThePolarityThePresetSaved` | TrackLinkTests | A route the preset saved with a polarity other than the default comes back with that polarity when Reset recreates it in a clip which lost it, so the modulation sounds as the preset does. |
| `RedoLeavesARouteAFailedResetNeverCreated` | TrackLinkTests | A Reset which runs out of memory creating a route keeps its action, holding only what it changed: redo, once memory is back, mustn't create the route the Reset never did. |
| `ResetUndoRestoresADeletedRoutesPolarityAfterTheDefaultChanges` | TrackLinkTests | Undoing a Reset which deleted a route gives it back the polarity it had, even one equal to the default when deleted, after the default changed. |
| `ResetRedoRecreatesARouteWithThePolarityTheResetGaveIt` | TrackLinkTests | Redoing a Reset which recreated a route gives it the polarity the Reset did, even after the default changed. |
| `ResetWithoutMemoryToRemoveARouteChangesNothing` | TrackLinkTests | Reset reserves the memory to rebuild the clip's patching before changing anything, so without it, it fails with nothing changed rather than zeroing a route it then can't delete, which would keep its slot playing nothing. |
| `ResetRecreatesALinkedMenuRouteWithTheMenusPolarity` | TrackLinkTests | A route the patch cable menu creates with Track Link takes the polarity the menu shows in every clip, and its baseline keeps it, so Reset recreating it in a clip which lost it gives it the same polarity. |
| `ResetUndoRestoresAZeroStrengthRouteItDeleted` | TrackLinkTests | Reset deletes a route left at zero strength with a zero baseline. Undo gives it back, with its polarity: restoring its snapshot alone would delete it again, as a route without automation, offset or baseline. Redo deletes it again. |
| `AResetWhichFailsBeforeChangingAnythingKeepsTheRedoHistory` | TrackLinkTests | A reset whose only change, recreating a route, fails for want of a slot, as too many patch cables, changes nothing, so it keeps the redo history, which an unrelated edit left, as a reset with nothing to change does. |
| `AResetRecordsAnAutomatedParametersClipValueAlone` | TrackLinkTests | A reset changes clip values alone, leaving curves as they are, so it records each value alone. Memory for one record is enough to reset an automated parameter, with none for a copy of its nodes, and undo gives back the clip value under the same curve. |
| `UndoingAResetOfTheAutomatedSongTempoKeepsItsTempos` | TrackLinkTests | The song's tempo automation is absolute, so a reset of its clip value keeps the tempos the curve plays, rebasing its nodes. Its record, of the value alone, gives back the clip value the same way, so undo and redo keep them too. |
| `AResetChangingNoRouteNeedsNoPatchingMemory` | TrackLinkTests | A reset which neither deletes nor recreates a route needs no memory to rebuild patching, so with only enough for its undo record it resets a clip with an unchanged route as it does one without. |
| `AResetDeletingARouteRecordsOnlyItsValue` | TrackLinkTests | A reset deleting a clip's own route records its value alone, which keeps the route's polarity, so undo brings it back as it was. Only a zero-strength route, which restoring its value would delete again, needs an entry of its own. |

### Patch cable reading

**Intent.** A sound's file can hold more patch cables than a sound does. The reader loads those that fit and drops
the rest without reading them.

**Detects.** A dropped cable's automation read into memory before it's thrown away.

| Test | Group | What it checks |
| --- | --- | --- |
| `ACablePastTheLimitIsDroppedUnread` | DroppedCableReadTests | A cable read once every slot is used is dropped without reading its automation: reading the file costs no memory for it, however long its automation. |
| `ADepthCableWithoutRoomIsDroppedUnread` | DroppedCableReadTests | A cable controlling a route's depth needs a slot as well as the route's: without both, it's dropped without reading its automation, and the route still loads. |

### Strings

**Intent.** A string set from another shares its memory, counting the strings which share it. Before sharing, it
checks the memory is a block the allocator gave out.

**Detects.** The check asking about an address other than the block's start, such as the string's text, four bytes
into its block, where the firmware's allocator would read the string's count as the block's size.

| Test | Group | What it checks |
| --- | --- | --- |
| `ACopySharesTheOriginalsMemory` | StringTests | A copy shares the original's memory, counted, and leaves it to the original once it's gone. |

## Test infrastructure

### Built on the firmware

- The tests link the firmware above its hardware and the stand-ins for what's below it (see
  `../firmware/README.md`). The firmware's own allocator isn't built: `mocks/memory.cpp` stands in for it,
  failing a chosen allocation on request, declining in-place growth and shrinking, so containers always take their
  copying paths, and rejecting interior and duplicate frees.
- What a test sets and reads of the firmware in place of its hardware and the user is in
  `../firmware/firmware_host.h`: the error the display last showed, playback running on the internal clock
  (`Playing`), and a UI open over the root one, as one is while a song is written (`SavingSong`).
- AutoParam privately owns the AutoParamData implementation. Standalone data fixtures prepare interpolation and
  undo inputs without mutable access to a live AutoParam's storage. There's no test-only friend, alternate
  implementation or access-check script.
- C++ compile-time assertions check that the internal value and curve helpers, mutable-base conversion and mutable
  node storage are inaccessible to ordinary callers.
- The production JSON writer writes into memory instead of a file, and the production JSON reader reads it back.

### The Track Link fixture

- `FirmwareSong` makes the song and what's in it with the calls the firmware makes: a synth or MIDI instrument
  (`StorageManager::createNewInstrument()`), its clips (`InstrumentClip::setInstrument()`), and an audio output.
  The song is destroyed as the firmware destroys one it replaces, with its clips and instruments.
- `LinkedWorld` is a song with three 32-tick clips of one synth with Track Link on. The synth starts with no routes,
  as a preset saved without any does, so a test adds the ones it needs. A new synth's other values are the
  firmware's, e.g. its oscillators' volumes are at their maximum and its volume at zero.
- Edits record into the production action logger, which undoes and redoes them as it does on the device, without
  redrawing or navigating.
- A test recording automation live, or restoring a route during playback, runs playback (`Playing`) and says how
  many ticks it is past the last event.
- The automation editor's region writes go through `ParamCollection::setRegionValue()`, which the tests call as the
  editor does. A sound template's check is tested through the `Output::linkedRoutesFit()` it calls, and a MIDI
  clip's CC loading through `MIDIParamCollection::readLayeredParam()`.
- MIDI input is sent through the firmware (`LearnedKnobs`): `ModControllableAudio::learnKnob()` learns a CC or
  pitch bend to a route or a parameter of the synth's sound, and a test's message enters where the MIDI engine hands
  it over, at `PlaybackHandler::midiCCReceived()` or `pitchBendReceived()`. From there everything is the firmware's,
  the synth passing it to its sound's learned knobs included. As in the firmware, a knob edits the output's active
  clip.
- The firmware's instruments are tested passing MIDI input on in `../instruments` (`InstrumentTests`), on the same
  build.

### What isn't covered

- Firmware allocator size classes, voice stealing, and rendering.
- Physical encoder input, whole UI transactions and menu commands. Changing a `ClipParamValue` directly tests that
  value object, not its callers.
- Whole-song loading and physical SD IO: there's no card, so the readers and writers are tested on their own.
- Whole-song save, reset and stop routing through the UIs, which is checked in the emulator (delugemu).
- Song loading's JSON reading of `midiParams`, which doesn't enter the JSON objects, and predates this format.
- Hardware: the tests run on the host only.

## Running

`ParameterTests` is built on the firmware, whose sources need 32-bit pointers, so only where the tests build
32-bit: on Linux, as in CI (`tests/CMakeLists.txt` adds `-m32` there). On macOS, build it in a Linux machine or
container with the multilib toolchain.

```sh
cmake -S tests -B build/tests -G Ninja
cmake --build build/tests --target UnitTests ParameterTests
ctest --test-dir build/tests -R '^(UnitTests|ParameterTests)$' --output-on-failure
```

Run a specific group directly with the standard CppUTest arguments, for example
`build/tests/unit/parameters/ParameterTests -g AutoParamTests -v` or
`build/tests/unit/UnitTests -g ParameterValueTests -v`. Add `-n <name>` for one test. The x86 PR workflow builds
and runs both binaries through CTest.

Undefined behaviour stops the test which reaches it in a build with `-DTESTS_UBSAN=ON`, which the x86 PR workflow
runs too:

```sh
cmake -S tests -B build/tests-ubsan -G Ninja -DTESTS_UBSAN=ON
cmake --build build/tests-ubsan --target ParameterTests
build/tests-ubsan/unit/parameters/ParameterTests
```

For AddressSanitizer, use a separate build directory. The runner checks for leaks itself after every test, and the
firmware's global objects are never destroyed, so LeakSanitizer is off:

```sh
cmake -S tests -B build/tests-asan -G Ninja \
  -DCMAKE_C_FLAGS='-fsanitize=address -fno-omit-frame-pointer' \
  -DCMAKE_CXX_FLAGS='-fsanitize=address -fno-omit-frame-pointer' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address'
cmake --build build/tests-asan --target ParameterTests
ASAN_OPTIONS=detect_leaks=0 build/tests-asan/unit/parameters/ParameterTests
```

To check every resolved render read against the parameters' layers, build with the firmware's verifier:

```sh
cmake -S tests -B build/parameter-verify -G Ninja -DPARAMETER_TESTS_RESOLVED_VERIFY=ON
cmake --build build/parameter-verify --target ParameterTests
build/parameter-verify/unit/parameters/ParameterTests
```

The run prints the verifier's counters and fails if any read mismatched. The x86 PR workflow runs it.
| `DeletingHibernatingInstrumentsDeletesTheirBackups` | TrackLinkTests | Deleting the instruments a song swap won't play deletes their backed-up parameters first, so no backup is left bound to the baselines they free. |
