# #5425's parameter tests, ported

Upstream PR #5425 ("Refactor/ parameters") tests its parameter layers in `tests/unit/parameters/`. These specs port
each test whose subject this model has, as legs over the model's lanes with upstream's values. A leg is named, as the
model's specs are, by the behaviour it pins; the tables below pair each upstream test name with its leg. Where the
mechanism differs (#5425 binds `ClipParamValue` objects to baselines; the model keeps a lane's clip offset and its
owner's baseline apart and adds them when read), each leg asserts upstream's behaviour through the model's functions.

Source: `upstream-pr/5425` at `9bdd98940`. #5425 is not merged; when it is, a2 re-checks this list against the merge
commit.

Each upstream test is in one of these places:

- **ported**: the spec and leg that port it.
- **a2**: #5425's layered song strings (the XML format), which plan a2 reads. a2 ported each of these; none is left here.
- **(b)**: layered editing, after the root-automation flip.
- **(c)**: Track Link, preset saves and the song baseline, plan (c).
- **not ported**: the model has no such mechanism, and why.

## parameter_value_tests.cpp (23)

`upstream_parameter_value_spec.cpp`. A `ClipParamValue` is a lane's clip value over its owner's baseline
(`clip_value`, `set_clip_value`); binding it to another baseline is `assign_values`, which keeps the value. An
`AutoParamValue` is a node offset over a base: a one-node lane read with `getValueAtPos`. The playback increments are
`lane_play`'s.

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| UneditedClipUsesPreset | ported: "an unedited clip reads its owner's baseline, following it as it changes" |
| ScalarEditDoesNotChangePreset | ported: "editing a clip's value stores an offset and leaves the baseline alone" |
| SharedPresetChangePreservesIndependentClipOffsets | ported: "two clips over one baseline each keep their offset when it changes" |
| FullWidthClipDifferencesAreRetained | ported: "a clip at one extreme over a baseline at the other keeps its whole 33-bit offset" |
| ReboundCopyHasIndependentClipValue | ported: "a copied clip value is edited without changing the original" |
| BindingDifferentPresetPreservesClipValue | ported: "moving a clip to another baseline keeps its value, recomputing the offset" |
| RebindingSamePresetPreservesClippedOvershoot | ported: "moving a clip to the baseline it has keeps an offset clamping hides" |
| InterpolationDoesNotOverflowOnLongFullWidthCurves | ported (`interpolate_offset`): "interpolating full-width offsets far into a long segment is exact" |
| SaturatingPlaybackIncrementRetainsWideEndpoints | ported (`lane_play::saturating_increment`): "a ramp's increment is exact for ordinary values and saturates at twice the widest offset" |
| FractionMultiplyIsExactBeyondSixtyFourBitProducts | ported (`lane_play::multiply_by_fraction_rounded`): "scaling by a 32-bit fraction is exact and rounds halves up beyond 64-bit products" |
| SampleIncrementSaturatesForTheWidestNodeOffsets | ported (`lane_play::sample_increment`): "a block's increment between the widest offsets saturates at any tempo" |
| SampleIncrementMatchesTheWideCalculation | ported (`lane_play::sample_increment`): "a block's 32-bit increment path matches the wide calculation" |
| ZeroOffsetFollowsSuppliedBase | ported: "automation with no offset reads its base" |
| CachedValueTracksBaseAndOffsetChanges | ported (no cache here: each read evaluates): "automation reads its offset over the base it is given, whatever it was before" |
| FullWidthDifferencesAreRetained | ported: "an automation offset spanning the whole range reads the far extreme" |
| OvershootSurvivesClamping | ported: "an automation offset past a limit reads clamped and is kept whole" |
| CopiedCacheUsesItsOwnBaseAndOffset | ported: "a copied automation value reads its own offset, apart from the original" |
| InterpolationPrecedesClamping | ported: "a ramp interpolates its offsets before adding the base and clamping" |
| RebindingPreservesSaturatedClipAdjustment | ported (no zero preset to detach from: the rebinding alone): "a clip value clamping hides survives a move to another baseline" |
| DetachingFullWidthAdjustmentRetainsBothSigns | ported (detaching is rebinding to a baseline of 0): "a clip value past the 33-bit offset range survives detaching and rebinding, either sign" |
| RebindingToOppositeExtremePreservesUnclampedValue | ported: "moving a clip to the opposite extreme keeps its unclamped value, and a later edit sets it plainly" |
| AdvancingACurrentValueMatchesFullEvaluation | ported as playback of an overshooting ramp: `lane_play` ticks give what `getValueAtPos` reads, held at the limit: "an overshooting ramp plays as it reads, held at the limit until its line comes back" |
| RebasedLinkedUndoRestoresTheEffectiveValue | (c): preset saves rebase the baseline |

## auto_param_tests.cpp (58)

`upstream_auto_param_spec.cpp`. upstream's fixture (a clip value of 125 over a preset of 100) is a lane over a
baseline; `AutoParamData` is the lane itself.

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| CopiedCurveIsWrittenAgainstADetachedClipValue | not ported: the layered string's writer; we never write #5425's format (and our save copies lane values, so nothing it writes can move during the write) |
| UnautomatedValueFollowsClipScalar | ported: "a lane without nodes plays its clip value, following each change" |
| NodesStoreOffsetsFromClipScalar | ported: "nodes are stored as offsets from the clip value" |
| InterpolatesRelativeNodes | ported: "interpolating relative nodes gives the value between them, leaving the clip value" |
| ClipScalarChangeShiftsCurveWithoutRewritingNodes | ported: "changing the clip value moves the curve without rewriting a node" |
| PresetChangeShiftsCurveWithoutRewritingNodes | ported: "changing the baseline moves the clip value and curve without rewriting a node" |
| RestoringScalarToPresetRetainsRelativeCurve | ported: "setting the clip value back to the baseline keeps the curve" |
| DeleteAutomationRestoresScalarFromBeforeAutomation | ported: "deleting the nodes returns the lane to its clip value" |
| WritesEvaluatedValueAndAbsoluteNodes | not ported: we write no legacy string; `automation_codec_spec` covers the strings we read |
| ReadingAbsoluteNodesAndRestoringScalarReconstructsOffsets | ported (`decode_automation`, `assign_values`, `set_base`): "reading absolute nodes and then the clip value rebuilds the offsets" |
| ReadsLegacyDecimalScalarAndRemovesExistingCurve | ported: "reading a decimal value sets the clip value and removes the curve" |
| AutoParamCloneOwnsIndependentCurveAndScalar | ported: "a copied lane owns its curve and clip value" |
| InterpolatesAcrossLoopBoundary | ported: "a ramp from the last node to the first wraps across the loop end" |
| InfiniteTimelineHoldsEndpointsOutsideCurve | ported: "without a loop, the first and last nodes' values hold outside the curve" |
| ReversePlaybackSelectsLeftValueAtSteppedNode | ported: "at a stepped node, forward play takes its value and reverse the one before" |
| DeletingAndRecreatingCurveRetainsClipBinding | ported: "a lane whose nodes are deleted follows its baseline, and a new curve is relative again" |
| UnboundParametersKeepFullWidthValuesWithoutAllocating | ported: "a lane without nodes holds either extreme without allocating" |
| UndoAndRedoSwapCurveOwnershipWithoutLosingScalarBinding | not ported: undo swaps whole lane values (`ConsequenceParamChange`), and a lane has no binding to lose; `edit-undo-redo` covers it |
| ClonePreservesEvaluatedCurveAndIndependentScalar | not ported: a lane holds no evaluated value; the independence is AutoParamCloneOwnsIndependentCurveAndScalar's leg |
| CollectionReadFollowsBaseChangesWithoutCacheInvalidation | not ported: no render-value cache; the players resolve each published lane |
| RenderReadReusesCurveValueUntilABaselineChanges | not ported: no render-value cache |
| OwnerClipValueEditUpdatesOnlyItsParameter | not ported: no value versions |
| ValueChangesOutsidePlaybackAdvanceTheValueVersion | not ported: no value versions |
| PlaybackScopeWritesItsParameterWithoutAdvancingTheVersion | not ported: no playback scopes or value versions |
| NestedPlaybackScopesRestoreTheOuterParameter | not ported: no playback scopes |
| RenderReadOfAnEmptiedCurveFollowsTheClipValue | not ported: a lane with no nodes reads its clip value by construction (DeletingAndRecreatingCurveRetainsClipBinding's leg) |
| RenderReadFollowsANewBinding | not ported: no render-value cache |
| CloneDoesNotReuseTheSourceEvaluation | not ported: no render-value cache |
| UndoKeepsLiveInterpolationAndOverrideContext | not ported: play state lives in the players, apart from the lane values undo swaps |
| ClearingBindingActivatesStandaloneValueAndRebasesNodes | ported (`assign_values` onto an unowned lane): "a lane moved off its baseline keeps its nodes' values" |
| UndoableTrimPreservesPlaybackStateAndSupportsUndoRedo | not ported: trimming is a kernel on a lane value (`param_edit_relative_spec`'s trim legs); play state is the players' |
| UndoableTrimPreservesFloatInterpolationAndRelativeOffset | not ported: as above |
| UndoPreservesScalarOvershootAfterLinkedBaselineChange | (c): linked baseline changes |
| ReusingZeroPresetRouteDoesNotChangeDetachedAutomation | not ported: no shared zero-baseline slots; a route's baseline is keyed by its depth id |
| ReusingAZeroPresetSlotLeavesOtherZeroRoutesBound | not ported: as above |
| UndoPreservesAutomatedScalarOvershootAndRelativeNodes | (c): linked baseline changes |
| LayeredStringRoundTripsSaturatedCurveAndScalar | ported (`upstream_layered_string_spec`): "keeps a clip value past 32 bits and each node's offset and interpolation" |
| LayeredStringUsesNarrowValuesUnlessTheyOverflow | ported (`upstream_layered_string_spec`): "reads a narrow value and a wide one" |
| LayeredStringReservesRoomForItsNodesAtOnce | ported (`upstream_layered_string_spec`): "holds exactly the nodes it read, room for no more" |
| LayeredStringOfWideOffsetsKeepsOnlyItsNodes | ported (`upstream_layered_string_spec`): "holds exactly its nodes when their offsets are wide" |
| LayeredStringCutShortKeepsOnlyTheNodesItRead | ported (`upstream_layered_string_spec`): "cut short by its read limit, holds only the nodes it read" |
| LayeredStringDropsNodesPastTheReadLimit | ported (`upstream_layered_string_spec`): "drops nodes at or past the read limit, keeping the clip value and the nodes before" |
| CloningPreservesUnclampedScalar | ported: "copying a lane keeps a clip value past the 32-bit range" |
| TempoClockClampsNegativeCurveWithoutDestroyingOffsets | not ported: tempo automation holds absolute tempos here (the spec's choice, #5425's own exception), so no clip value moves the curve below zero |
| SavingPresetRebasesClipsWithoutChangingScalarOrCurve | (c): preset saves |
| TempoUndoAndRedoRestoreCoalescedScalarAndClockWithoutChangingCurve | not ported: tempo's undo is the song's own record, and its curve holds absolute tempos |
| LayeredStringReadsNoNodesWhenAutomationIsNotRead | ported (`upstream_layered_string_spec`): "reads no nodes with a read limit of zero, only the clip value" |
| LayeredStringsReadHexDigitsInEitherCase | ported (`upstream_layered_string_spec`): "reads hex digits in either case, and a character that is none is unsupported" |
| MalformedLayeredStringDoesNotChangeLoadedValue | ported (`upstream_layered_string_spec`): "is unsupported when cut short, of a later version, legacy or wide and cut" |
| PresetSaveRetainsSerializedValueWhileAutomationAdvances | (c): preset saves |
| SavingSongDoesNotCaptureOrChangePresetBaseline | (c): preset saves |
| LayeredStringSurvivesCableLoadAndClone | ported (`upstream_layered_string_spec`): "keeps a cable's clip value past 32 bits and its node's offset"; its cable (`upstream_5425_song_spec`, a scene spec): "keeps a cable's wide clip value and its node through a load and a copy" |
| PresetSaveSnapshotIndexesMultipleParametersAndKeepsLastWrittenValue | (c): preset saves |
| LayeredStringRetainsValuesBeyondEndpointDifferences | ported (`upstream_layered_string_spec`): "keeps a clip value and an offset far past any difference of two 32-bit values" |
| PackedNodeOffsetsRoundTripAndSaturate | ported (`RelativeParamNode` holds 63 bits where #5425's node holds 56; the limits are the model's): "a node's packed offset holds every value in its 63 bits and saturates at the limits" |
| LayeredStringStopsAtOffsetsBeyondNodeStorage | ported (`upstream_layered_string_spec`): "ends the curve at an offset past what it holds, keeping the clip value" |
| ReconcilingLoadedTempoDoesNotShiftSavedScalarOrNodes | ported (`upstream_5425_song_spec`): "keeps a #5425 song's saved tempo while it plays at the root's" and "keeps an automated tempo lane through our own save and load" |
| LinkedUndoKeepsWhatARebasedBaselineCannotHoldAsAnOffsetShift | (c): preset saves and linked undo |

## param_manager_tests.cpp (28)

`upstream_param_manager_spec.cpp`. A `ParamManager`'s allocation, cloning and stealing are the engine's; the model's
lanes are values it copies, so those tests have no counterpart.

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| PatchedSetupUsesOneAlignedAllocation | not ported: engine allocation |
| DestructionReleasesAllCollectionsAndSharedBlock | not ported: engine allocation |
| RepeatedSetupPreservesExpressionAndReleasesOldCollections | not ported: engine allocation |
| RemovingMainCollectionsRetainsExpression | not ported: engine allocation |
| CloneOwnsIndependentCollectionsAndAutomation | not ported: lanes are values; a copy owns its nodes |
| CloneAllocatesOneMainBlockAndSeparateExpressionBlock | not ported: engine allocation |
| CloneReplacesDestinationMainCollectionsButRetainsExpression | not ported: engine allocation |
| StealReleasesDestinationAndKeepsBothExpressionsByDefault | not ported: engine allocation |
| StealTransfersExpressionWhenDestinationHasNone | not ported: engine allocation |
| StealDiscardsSourceExpressionWhenDestinationAlreadyHasOne | not ported: engine allocation |
| SelfStealDoesNothing | not ported: engine allocation |
| SetupFailurePreservesExistingCollections | not ported: engine allocation |
| AStandaloneUnpatchedSetsCloneHasItsOwnResolvedValues | not ported: no render-value cache |
| ASoundsUnpatchedSetKeepsItsResolvedValuesInTheSharedBlock | not ported: no render-value cache |
| ExpressionAllocationFailureLeavesMainCollectionsIntact | not ported: engine allocation |
| CloneAllocationFailuresPreserveSourceAndDestination | not ported: engine allocation |
| BeenClonedRepairsShallowCopyWithoutFreeingOriginal | not ported: engine allocation |
| FailedBeenClonedClearsBorrowedPointers | not ported: engine allocation |
| MIDISetupReplacesPatchedBlockAndPreservesExpression | not ported: engine allocation |
| EmptyAndExpressionOnlyManagersCanBeCloned | not ported: engine allocation |
| CloneWithoutAutomationKeepsValuesButDoesNotShareNodes | not ported: engine cloning; a lane value copied without nodes is a value |
| CloneKeepsAnUnautomatedParameterSaturatedOffset | ported: "a copied lane keeps the part of its clip value a raised baseline hides" |
| JsonExpressionDataLoadsAutomationAndTheFollowingField | not ported: #5425's JSON reader; ours reads a DOM, and `song-roundtrip` covers expression data |
| EmptyJsonExpressionDataLeavesTheFollowingField | not ported: as above |
| ShiftingAnAutomatedValueShiftsWhatRemovingTheAutomationLeaves | ported (`shiftValues`): "shifting an automated lane shifts its clip value too, which removing the nodes leaves" |
| ShiftingAnAutomatedVolumeShiftsWhatRemovingTheAutomationLeaves | not ported: no lane shifts volume by decibels here |
| ConvertingAutomatedAftertouchConvertsWhatRemovingTheAutomationLeaves | ported (`transposeCCValuesToChannelPressure`): "converting automated aftertouch to channel pressure converts the clip value too" |
| ProductionSorterKeepsRecordsTogether | not ported: no QuickSorter in the model |

## param_render_values_tests.cpp (7)

None ported: the tests are of #5425's render-value cache, and the model has none. The players resolve each published
lane (baseline + clip offset + node offset, clamped) as they play it.

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| FirstReadResolvesEveryValue | not ported: no render-value cache |
| ReadsReuseResolvedValuesUntilAValueChanges | not ported: no render-value cache |
| ClipValueEditAfterPopulationIsRead | not ported: no render-value cache |
| BaselineEditAfterPopulationIsRead | not ported: no render-value cache |
| AutomatedParameterReadsItsCurve | not ported: no render-value cache |
| PlaybackUpdatesTheResolvedValueWithoutARefresh | not ported: no render-value cache |
| CloneResolvesFromItsOwnLayers | not ported: no render-value cache |

## dropped_cable_read_tests.cpp (2)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| ACablePastTheLimitIsDroppedUnread | ported (`upstream_cable_spec`): "drops a cable past the limit before testing its amount" |
| ADepthCableWithoutRoomIsDroppedUnread | ported (`upstream_cable_spec`): "drops a depth cable with no room before testing its amount, and keeps its route" |

## midi_param_tests.cpp (10)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| NewParameterUsesBoundPreset | not ported: no `MIDIParamVector` preset binding; a new CC lane is an offset of 0 over its baseline, as `upstream_parameter_value_spec`'s "an unedited clip reads its owner's baseline, following it as it changes" pins |
| AllKeysRemainUniqueAndSortedIncludingAbove127 | not ported: `MIDIParamVector`'s sorted storage and its internal keys above 127 |
| InsertionRelocationPreservesScalarAndAutomationBinding | not ported: `MIDIParamVector` relocation; a CC lane is a value, with no binding to move |
| DeletionRelocationRebindsSurvivingParameter | not ported: `MIDIParamVector` relocation, as above |
| RejectsOutOfRangeKeys | not ported: `MIDIParamVector`'s key range (0 to 255), a storage mechanism |
| DetachedBackupSurvivesPresetDestructionAndRebinding | not ported: `MIDIParamVector` backups and preset pointers; a lane holds its offset, with no preset to free |
| SaturatedBackupSurvivesOwnerDestructionAndRebinding | not ported: `MIDIParamVector` backups as storage; the wide value through a rebinding is `upstream_parameter_value_spec`'s "a clip value past the 33-bit offset range survives detaching and rebinding, either sign" |
| LayeredStringSurvivesLoadAndVectorRelocation | ported (`upstream_5425_midi_spec`, a scene spec): "keeps a CC's wide clip value and its node through a load and the CCs made after it" |
| ControlReadDoesNotCreateMissingCCOrAllocateAutomation | (c): control-value reads of a CC the clip lacks |
| ControlReadDistinguishesBaselineScalarAndAutomation | (c): control-value reads of each layer (baseline, clip value, playing value) |

## parameter_control_value_tests.cpp (7)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| ScalarReadsDoNotRequireAutomationOrAllocateCurveStorage | (c): control-value reads (the baseline under Track Link, else the clip value) |
| AutomatedControlReadsChoosePresetClipOrLiveValue | (c): control-value reads of an automated param's layers |
| ClipEditPreservesCurveAndLiveInterpolationState | (b): a knob over automation moves the curve with the clip value (the interpolation state it keeps is the players') |
| ClipEditRetainsUnclampedCurveOvershoot | (b): a knob edit pushing the curve past the range keeps its offsets |
| PatchCableEditUsesSameScalarOperation | (b): a route's knob edit moves its curve as any param's does |
| EditingInterfaceUpdatesTheLiveParameterWithReadOnlyInspection | not ported: `AutoParam`'s read-only view and its node storage, upstream class mechanics |
| LiveParameterSerializationReportsTheWrittenValue | not ported: we never write #5425's format (the value the write reports feeds preset saves, (c)'s) |

## parameter_io_tests.cpp (14)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| JsonParameterTablesReadValuesAndLeaveFollowingSibling | ported (`upstream_5425_midi_spec`; a CC is 0 to 127, so p255 and the full-width id are passed over): "reads a CC table's extremes and passes over keys that name no CC, XML or JSON" |
| EmptyJsonParameterTableDoesNotConsumeNextValue | ported (`upstream_5425_midi_spec`): "makes every CC 0 under an empty CC table, and reads on after it" |
| UnknownJsonFieldsAreSkippedWithoutLosingNextParameter | ported (`upstream_5425_midi_spec`): "reads a CC table's extremes and passes over keys that name no CC, XML or JSON" |
| UnknownJsonValuesIgnoreBracesAndQuotesInStrings | not ported: the streaming reader's skip of a string; our baseline codec reads the parsed value tree |
| UnknownJsonLiteralsDoNotConsumeFollowingParameters | not ported: the streaming reader's skip of a literal under a key that is no id; our codec reads the parsed tree |
| UnknownJsonNumbersDoNotConsumeFollowingParameters | not ported: the streaming reader's skip of a number's forms under a key that is no id; our codec reads the parsed tree |
| OnlyCanonicalRouteIdsAreValid | ported (`upstream_5425_song_spec`; by name: the reserved-bit case has no key): "loads no route a cable key does not name in full" |
| ANestedJsonParameterValueIsSkippedWhole | ported (`upstream_5425_midi_spec`): "passes over a CC value that is not a whole number, reading the next" |
| AJsonParameterValueOfAnotherTypeIsSkippedWhole | ported (`upstream_5425_midi_spec`; ours passes over 1.5 and -2e3, which upstream reads as 1 and -2: our saves write whole numbers): "passes over a CC value that is not a whole number, reading the next" |
| ASongsJsonBaselineOfAnotherTypeIsSkippedWhole | ported (`upstream_5425_song_spec`; in a #5425 XML song a value passed over leaves its param unnamed, so the first clip's value is its baseline): "reads a baseline only from a whole number, XML or JSON" |
| ASongsJsonRouteBaselineOfAnotherTypeIsSkippedWhole | ported (`upstream_5425_song_spec`; ours keeps a route's polarity at amount 0 where upstream drops the route, since our save writes a polarity alone for an amount of 0): "reads a route's amount only from a whole number" |
| ALayeredJsonParameterOfAnotherTypeIsSkippedWhole | not ported: a #5425 song is XML, and we read layered strings only there (our JSON holds lanes as offsets) |
| ANestedJsonNamedParameterValueIsSkippedWhole | ported (`upstream_5425_song_spec`): "reads a baseline only from a whole number, XML or JSON" |
| XmlParameterTablesUseTheSameReaderAndPreserveSiblings | ported (`upstream_5425_song_spec`): "loads a #5425 synth song with every value" (each `presetPatchedParams` value, INT32_MIN included, and the song after it); its `presetMidiValues` (`upstream_5425_midi_spec`): "reads a #5425 MIDI clip's CCs and their baselines" |

## parameter_save_tests.cpp (14)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| APresetSavesARoutesStrengthAsHeard | (c): a preset save records a route's strength as heard |
| APresetRecordsADepthRouteOfARouteWithoutStrengthAtZero | (c): a preset save records a depth route of a missing route at 0 |
| ASongKeepsADepthRouteWhosePrimaryRouteIsMissing | ported (`upstream_5425_song_spec`): "keeps an absent route's depth curves" and "keeps an absent route's depth curve in a clip whose every other cable slot is used" |
| MidiCurveEditedDuringSaveIsWrittenFromOneCopy | not ported: we never write #5425's format |
| MidiCCAddedDuringSaveIsCreatedAndEachCCIsWrittenOnce | not ported: we never write #5425's format |
| JsonMidiCCsAreWrittenAsReadableStrings | not ported: we never write #5425's format |
| ExpressionAutomationStartedDuringSaveIsWrittenFromOneCopy | not ported: we never write #5425's format |
| LayeredStringIsWrittenFromOneCopyWhileTheParameterChanges | not ported: we never write #5425's format |
| ASongSavesARoutesPolarityWithItsStrength | not ported: we never write #5425's format |
| CopyingAParameterToWriteItAnnouncesNothing | not ported: we never write #5425's format, and there are no value versions to announce |
| LayeredStringReportsNodesItCouldNotHold | ported (`upstream_5425_song_spec`): "fails the load when a curve cannot be held" |
| ACurveWithoutMemoryForItsNodesFailsTheLoad | ported (`upstream_5425_song_spec`): "fails the load when a curve cannot be held" (a patched param's curve; upstream tries an expression's and a cable's) |
| UnreadableJsonStringsLeaveFollowingParametersReadable | not ported: a #5425 song is XML; its XML twin is the a2 row below |
| UnreadableXmlStringsLeaveFollowingParametersReadable | ported (`upstream_5425_song_spec`): "reads past each unreadable layered expression string" |

## string_tests.cpp (1)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| ACopySharesTheOriginalsMemory | not ported: the firmware's reference-counted `String`, no parameter layer |

## track_link_tests.cpp (172)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| LinkedEditCreatesTheRouteInEveryClip | (c): Track Link's linked edit creates and follows routes in every clip |
| AnEditCreatingARouteInAFullClipShowsTooManyPatchCables | (c): a control's or linked edit's route needs a slot in every clip, or changes nothing |
| ALinkedEditWithoutASharedStrengthSlotIsTooManyPatchCables | (c): a control's or linked edit's route needs a slot in every clip, or changes nothing |
| AControlOfAMissingRouteLeavesItToTheLinkedEdit | (c): a control of a route or CC the clip lacks leaves it to the linked edit |
| AnOwnerWithoutKnobParametersLeavesNoCollection | not ported: a model-stack lookup's leftover collection, an engine mechanism |
| ALinkedEditNeedingAFullClipsSlotChangesNothingButClearingNeedsNone | (c): a control's or linked edit's route needs a slot in every clip, or changes nothing |
| AnUnchangedSharedValueRestoresARouteAClipLacks | (c): Track Link's linked edit creates and follows routes in every clip |
| UndoingLinkedEditsLeavesNoRoutesInBackups | (c): undo and redo of Track Link's linked edits and clears |
| EachUndoAndRedoRestoresThePolaritiesItsDeletionLeft | (c): undo and redo of Track Link's linked edits and clears |
| UndoingALinkedClearRestoresTheDeletedPolarities | (c): undo and redo of Track Link's linked edits and clears |
| UndoingALinkedClearDoesntGiveTheRouteToAClipWhichLackedIt | (c): undo and redo of Track Link's linked edits and clears |
| UndoingALinkedClearSucceedsWhenAClipWhichLackedTheRouteIsFull | (c): undo and redo of Track Link's linked edits and clears |
| RestoringAMissingRouteAtAnUnchangedStrengthIsUndoable | (c): undo and redo of Track Link's linked edits and clears |
| SavingAPresetWithoutARouteRemovesItFromBackups | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| SavingAPresetWhichReplacesARouteFitsAFullClip | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| SavingAPresetWhoseRouteAFullClipLacksIsTooManyPatchCables | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| UndoingALinkedClearAfterItsBaselineSlotWasReused | (c): undo and redo of Track Link's linked edits and clears |
| UndoingAStrengthChangeThroughZeroRestoresPolarities | (c): undo and redo of Track Link's linked edits and clears |
| RestoringARouteAtAnUnchangedStrengthUpdatesTheActiveClip | (c): a linked edit or its undo recreating a route updates the active clip |
| SavingAPresetWhichZeroesARouteAndAddsAnotherFitsAFullClip | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| SavingARouteAtItsUnchangedStrengthGivesItToAClipWhichLacksIt | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| RedoAfterAnUndoWithoutMemoryForASnapshotRestoresTheRoute | (c): undo and redo of Track Link's linked edits and clears |
| RestoringAPolarityUpdatesTheActiveClip | (c): a linked edit or its undo recreating a route updates the active clip |
| AMidiPresetSaveWithoutMemoryChangesNoBaseline | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| UndoingAnActionWhichSwappedRoutesInAFullClip | (c): undo and redo of Track Link's linked edits and clears |
| UndoingALinkedClearRebindsARouteWhichKeptItsOffset | (c): undo and redo of Track Link's linked edits and clears |
| UndoWithoutMemoryForANoteStillDeletesACreatedRoute | (c): undo and redo of Track Link's linked edits and clears |
| AMidiCcLoadsAtItsClipValueSoItsFirstValueIsSent | ported (`upstream_5425_midi_spec`): "sends each automated CC at the first play after a load"; its start that cannot send: "keeps the first-play send for a start that cannot send" |
| AMidiPresetSaveWithoutMemoryForACcGivesItToNoClip | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| AMidiPresetSaveOfSeveralCcsWithoutMemoryGivesAClipNone | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| ALinkedMidiEditWithoutMemoryKeepsTheRedoHistory | (c): a linked edit, clear or recall changes every clip or none |
| AFullLoopEditOfAnAutomatedRouteLeavesOtherRoutes | (b): automation editor writes, recording, pasting and trimming over the clip value |
| ALinkedEditWithoutMemoryToPatchARouteKeepsEachClipsPatching | (c): a linked edit, clear or recall changes every clip or none |
| SavingAPresetGivesACreatedRouteTheSavedPolarity | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| ARouteAClipCreatesFollowsTheBaselineOnlyWithTrackLink | (c): Track Link's linked edit creates and follows routes in every clip |
| RecallingALinkedRouteRestoresItAtItsFullStrength | (c): Track Link's linked edit creates and follows routes in every clip |
| UndoingARouteSwapWithAFullBaselineTable | (c): undo and redo of Track Link's linked edits and clears |
| ClearingARouteWithoutABaselineSlotNeedsNone | (c): a control's or linked edit's route needs a slot in every clip, or changes nothing |
| SavingAnInheritedMidiCCGivesItToClipsLackingIt | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| RedoingAResetRecreatesARouteAtItsBaseline | (c): Reset Param Values |
| ResettingWithoutMemoryForTheBaselinesChangesNothing | (c): Reset Param Values |
| ResettingToBaselinesTakenLateIsRefused | (c): Reset Param Values |
| ACloneTakesWhetherItsBaselinesMayBeLate | (c): Reset Param Values |
| UndoingALinkedEditAfterAFailedBindRestoresTheClipValue | (c): undo and redo of Track Link's linked edits and clears |
| APresetSaveAllowsResettingToBaselinesTakenLate | (c): Reset Param Values |
| UndoingAResetWithoutMemoryRemovesTheRouteOrFails | (c): Reset Param Values |
| UndoingAResetWithoutMemoryRestoresADeletedRouteOrFails | (c): Reset Param Values |
| UndoingAResetWithoutASlotForADeletedRouteIsRefused | (c): Reset Param Values |
| UndoingAResetWhichExchangedRoutesInAFullClip | (c): Reset Param Values |
| RedoingAResetWithoutMemoryDeletesTheRouteOrFails | (c): Reset Param Values |
| RedoingAResetWithoutASlotForTheRouteIsRefused | (c): Reset Param Values |
| TemplateRoutesMustAllFitInEveryLinkedClip | (c): a sound template sets its routes through linked edits, in every clip or none |
| TemplateRoutesMustAllHaveSharedStrengthSlots | (c): a sound template sets its routes through linked edits, in every clip or none |
| WritingZeroOverTheWholeLoopReportsTheRouteGone | (b): automation editor writes, recording, pasting and trimming over the clip value |
| RecordingIntoAShortLoopLeavesOtherRoutes | (b): automation editor writes, recording, pasting and trimming over the clip value |
| PastingACurvePastTheRangeKeepsItsShape | (b): automation editor writes, recording, pasting and trimming over the clip value |
| ClearingARouteWithoutMemoryKeepsOtherRoutes | (c): a linked edit, clear or recall changes every clip or none |
| RecallingARouteWithoutMemoryCreatesItInNoClip | (c): a linked edit, clear or recall changes every clip or none |
| SavingAPresetWithoutMemoryForPatchingChangesNothing | (c): a preset save rebases the baselines and gives every clip the saved routes and CCs |
| LoadingSynthBaselinesWithoutMemoryFails | not ported: the tables are `std::map`s, which take no allocator the host can fail at one size; a load that runs out of memory is "fails the load when a curve cannot be held" |
| DeletingCablesWithReservedPatchingCantFail | not ported: ParamManager backups and patching-memory reservation (engine allocation) |
| HoldingARegionKeepsItsValuePastTheRange | (b): automation editor writes, recording, pasting and trimming over the clip value |
| HoldingARegionKeepsTheLiveValuePastTheRange | (b): automation editor writes, recording, pasting and trimming over the clip value |
| ARegionWriteRampsOnlyWhenAsked | (b): automation editor writes, recording, pasting and trimming over the clip value |
| TrimmingACurveToOneNodeKeepsItsValue | (b): automation editor writes, recording, pasting and trimming over the clip value |
| ARoutesKnobShowsTheStrengthPlayed | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| ARouteClearedDuringASongSaveKeepsItsDepthRoutes | not ported: we never write #5425's format (edits arriving during its song write) |
| DuplicatingAClipKeepsTheDepthCurveOfAClearedRoute | (c): the dormant depth curve of a route a linked clear removed, and its restoring |
| ADepthRouteDeletedDuringASongSaveIsntSaved | not ported: we never write #5425's format (edits arriving during its song write) |
| DoublingAClipRepeatsTheDepthCurveOfAClearedRoute | (c): the dormant depth curve of a route a linked clear removed, and its restoring |
| RestoringARouteDuringPlaybackPlaysItsDepthAutomation | (c): the dormant depth curve of a route a linked clear removed, and its restoring |
| PastingOverEveryNodeKeepsTheCurrentValue | (b): automation editor writes, recording, pasting and trimming over the clip value |
| UndoingARecreatedRouteWithoutMemoryRemovesItOrFails | (c): undo and redo of Track Link's linked edits and clears |
| UndoingTwoLinkedClearsWithoutMemoryRestoresBothOrNeither | (c): undo and redo of Track Link's linked edits and clears |
| AnUndoRefusedForMemoryKeepsTheHistory | (c): undo and redo of Track Link's linked edits and clears |
| RestoringARouteDuringPlaybackTakesItsDepthUpFromThePlayPosition | (c): the dormant depth curve of a route a linked clear removed, and its restoring |
| ABackedUpManagersCollectionsCountAsPresentForUndo | not ported: ParamManager backups and patching-memory reservation (engine allocation) |
| AConsequenceHearsItsActionFinishRevertingInEachDirection | not ported: the ordering of #5425's undo consequences |
| ARouteALinkedEditCreatesTakesTheMenusPolarityInEveryClip | (c): the polarity of a route a linked edit creates |
| ARouteALinkedEditCreatesTakesTheEditedRoutesPolarity | (c): the polarity of a route a linked edit creates |
| UndoingALinkedClearWithoutASlotForTheRouteIsRefused | (c): undo and redo of Track Link's linked edits and clears |
| ShiftingAClipMovesARestoredDormantCurveOnce | (c): the dormant depth curve of a route a linked clear removed, and its restoring |
| ALinkedClearWithoutMemoryDeletesTheRouteEverywhereOrNowhere | (c): a linked edit, clear or recall changes every clip or none |
| TheFirstLinkedEditMovesARouteAClipCreatedOnItsOwn | (c): Track Link's linked edit creates and follows routes in every clip |
| RestoringARouteBetweenEventsTakesItsDepthUpFromTheLivePosition | (c): the dormant depth curve of a route a linked clear removed, and its restoring |
| UndoingALinkedClearWithoutARouteSnapshotOrASlotIsRefused | (c): undo and redo of Track Link's linked edits and clears |
| RecallingARouteGivesItTheEditedRoutesPolarity | (c): the polarity of a route a linked edit creates |
| UndoingALinkedClearWithoutASharedStrengthSlotIsRefused | (c): undo and redo of Track Link's linked edits and clears |
| UndoingARouteSwapCountsTheSlotAnUnsnapshottedClearFrees | (c): undo and redo of Track Link's linked edits and clears |
| RecordingIntoTheArrangementCopiesAClipValuePastItsRangeWhole | (c): an arrangement repeat copying a value a shared-baseline change pushed past its range |
| ArrangementRepeatCopiesAnAutomatedValuePastItsRangeWhole | (c): an arrangement repeat copying a value a shared-baseline change pushed past its range |
| ResetRecreatesARouteWithThePolarityThePresetSaved | (c): Reset Param Values |
| RedoLeavesARouteAFailedResetNeverCreated | (c): Reset Param Values |
| ResetUndoRestoresADeletedRoutesPolarityAfterTheDefaultChanges | (c): Reset Param Values |
| SampleTemplateFitCountsTheRoutesALateBindCaptures | (c): a sound template sets its routes through linked edits, in every clip or none |
| ResetRedoRecreatesARouteWithThePolarityTheResetGaveIt | (c): Reset Param Values |
| ArrangementRepeatWithoutTheAutomationCopiesTheWholeValueUnderIt | (c): an arrangement repeat copying a value a shared-baseline change pushed past its range |
| AnAutomatedArrangementRepeatTakesTheValueAnUnautomatedSourcePlays | (c): an arrangement repeat copying a value a shared-baseline change pushed past its range |
| ResetWithoutMemoryToRemoveARouteChangesNothing | (c): Reset Param Values |
| ATemplateAddingNoRoutesBindsTheBaselinesItsEditsNeed | (c): a sound template sets its routes through linked edits, in every clip or none |
| ResetRecreatesALinkedMenuRouteWithTheMenusPolarity | (c): Reset Param Values |
| ALinkedEditRecreatesARouteWithItsBaselinesPolarity | (c): the polarity of a route a linked edit creates |
| ResetUndoRestoresAZeroStrengthRouteItDeleted | (c): Reset Param Values |
| AResetWhichFailsBeforeChangingAnythingKeepsTheRedoHistory | (c): Reset Param Values |
| ASongKeepsThePolarityOfEachRoutesBaseline | (c): Reset after a save and reload (reading the polarities is "reads each route's layered amount and polarity"; we never write #5425's format) |
| AResetRecordsAnAutomatedParametersClipValueAlone | (c): Reset Param Values |
| AClipValueEditRecordsTheValueAlone | (b): a clip value edit under automation, and its undo |
| UndoingAResetOfTheAutomatedSongTempoKeepsItsTempos | (c): Reset Param Values |
| APresetSaveShiftsAnEarlierClipValueEditsRecord | (c): a preset save rebasing the baseline under earlier undo records |
| UndoingAClipValueEditWhichDeletedARouteRecreatesIt | (b): a clip value edit under automation, and its undo |
| AnArrangementRepeatStartsWhereTheLastOneEnded | (c): an arrangement repeat copying a value a shared-baseline change pushed past its range |
| UndoingALinkedEditRestoresTheBaselinePolarity | (c): undo and redo of Track Link's linked edits and clears |
| ASongSaveKeepsEachRoutesStrengthAndPolarityTogether | not ported: we never write #5425's format (edits arriving during its song write) |
| UndoingAnEditWhichDeletedARouteRestoresItsPolarity | (b): a clip value edit under automation, and its undo |
| AResetChangingNoRouteNeedsNoPatchingMemory | (c): Reset Param Values |
| ReorderedBaselineFieldsKeepRoutePolarities | ported (`upstream_5425_song_spec`): "reads a route's polarity whichever table comes first" |
| ALiveInputUpdatesOnlyItsOwnResolvedValue | not ported: no render-value cache or value versions |
| ALiveInputToARouteUpdatesOnlyItsOwnResolvedStrength | not ported: no render-value cache or value versions |
| AResetDeletingARouteRecordsOnlyItsValue | (c): Reset Param Values |
| UndoingAStrengthEditLeavesAPolaritySavedSince | (c): undo and redo of Track Link's linked edits and clears |
| RedoWithoutARouteSnapshotGivesCreatedRoutesTheChosenPolarity | (c): undo and redo of Track Link's linked edits and clears |
| MidiFollowTracksTheValuePlayingDuringPlayback | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| AFollowingControllerMovesTheCurveByItsOwnMovement | (b): a controller over automation moves the clip value and the curve with it |
| MidiFollowShowsTheSharedBaselineWithTrackLink | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| ATemplateChangingNoCableNeedsNoPatchingMemory | (c): a sound template sets its routes through linked edits, in every clip or none |
| ATemplateWithoutCableSlotsShowsTooManyPatchCables | (c): a sound template sets its routes through linked edits, in every clip or none |
| ATemplateWhoseCablesAreAllThereNeedsNoPatchingMemory | (c): a sound template sets its routes through linked edits, in every clip or none |
| ASampleTemplateReservesThePatchingOfEveryClip | (c): a sound template sets its routes through linked edits, in every clip or none |
| AFailedLinkedEditShowsTheStrengthTheRouteHas | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| AnEditWhichDeletedARouteShowsZero | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| DeletingArrangerTimeKeepsTheStepBeforeTheCut | (b): cutting or inserting arranger time edits a curve without exposing the value under it |
| ALinkedEditDuringASongSaveKeepsClipsSavedTogether | not ported: we never write #5425's format (edits arriving during its song write) |
| AnUnreadableMidiValueLeavesItsCcAlone | ported (`upstream_5425_midi_spec`): "leaves a CC an unreadable string names alone" |
| NudgingAStepOverTheLoopEndOntoTheOtherKeepsItsValue | (b): automation editor writes, recording, pasting and trimming over the clip value |
| AnOlderSongsCcIsSentOnTheFirstPlay | ported (`upstream_5425_midi_spec`): "sends an older song's CCs at the first play too" |
| ALinkedClearDuringASongSaveKeepsTheRouteInEveryClip | not ported: we never write #5425's format (edits arriving during its song write) |
| ASongSaveKeepsEachBaselineSlotsRoute | not ported: we never write #5425's format (edits arriving during its song write) |
| AFollowingControllerSettingTheSameValueAgainChangesNothing | (b): a controller over automation moves the clip value and the curve with it |
| MidiFollowShowsAClipNotPlayingAtItsClipValue | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| ASongSaveKeepsARoutesStrengthAndPolarityAsTheyWere | not ported: we never write #5425's format (edits arriving during its song write) |
| DeletingArrangerTimeOverEveryStepKeepsTheValueAfterTheCut | (b): cutting or inserting arranger time edits a curve without exposing the value under it |
| DeletingArrangerTimeThroughTheLastStepKeepsTheValueAfterTheCut | (b): cutting or inserting arranger time edits a curve without exposing the value under it |
| RecordingAutomationLeavesOtherCollectionsResolved | not ported: no render-value cache or value versions |
| AHeldRampFollowsTheCurveThroughEditsWithoutAllocating | not ported: no held ramp in a collection: the players step the published lanes (`lane_play`) |
| AVerifyBuildCatchesAHeldRampSteppingOffItsCurve | not ported: no held ramp in a collection: the players step the published lanes (`lane_play`) |
| ACloneOfAnAutomatedSetTicksWithoutAllocating | not ported: no held ramp in a collection: the players step the published lanes (`lane_play`) |
| ANodeEventLeavesTheBaselineUnread | not ported: no cached evaluation base; a lane reads its baseline from the model |
| ADeletedRoutesSlotLetsGoOfItsBaseline | not ported: no binding of a clip value to a baseline slot; a route's baseline is keyed by its depth id |
| ALinkedEditOfAFixedParameterBindsNoBoundClip | (c): linked edits of the shared baseline (binding as #5425 does it is not the model's) |
| DeletingArrangerTimeKeepsARampRunningIntoTheCut | (b): cutting or inserting arranger time edits a curve without exposing the value under it |
| AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit | (c): a control of a route or CC the clip lacks leaves it to the linked edit |
| DeletingArrangerTimeKeepsBothPassagesAsTheyPlayed | (b): cutting or inserting arranger time edits a curve without exposing the value under it |
| DeletingArrangerTimeAddsNoNodeItDoesntNeed | (b): cutting or inserting arranger time edits a curve without exposing the value under it |
| UndoingAnArrangerInsertRestoresTheFadeItStretched | (b): cutting or inserting arranger time edits a curve without exposing the value under it |
| MidiInputDuringASongSaveEndsAsAfterIt | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AClearSentDuringASongSaveAfterAFailedBindRemovesTheRoute | not ported: we never write #5425's format (edits arriving during its song write) |
| MidiInputHandledAfterASongSaveIsRecordedForUndo | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| MidiInputPastWhatASongSaveKeepsIsDroppedAndReported | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| ALinkedEditReachingTheSetterDuringASongSaveIsRefused | not ported: we never write #5425's format (edits arriving during its song write) |
| EveryControlShowsWhatATurnEditsOrTheValuePlaying | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| ARouteTheClipLacksShowsTheValueATurnEdits | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| ShowingARouteTheClipLacksLeavesItsSlotFree | (c): control-value display (what a knob, the editor or MIDI Follow shows) |
| AnEditRecordingAutomationDuringASongSaveAppliesAtOnce | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AControllerRecordedDuringASongSaveKeepsItsTicks | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| ARecordingClipsEditIsntMadeAgainOnceTheSongIsWritten | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AnEditRecordedDuringASongSaveHasUndo | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| ARecordedEditWithoutMemoryForItsAutomationSetsTheClipsValue | (b): recording a knob turn into automation |
| ACCLearnedToACommandIsntOfferedToParameters | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AnMPEMemberChannelsCCIsntOfferedToLearnedParameters | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| PitchBendLearnedToAParameterWaitsForASongWrite | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| APitchBendARecordingClipTookIsntMadeAgainOnceTheSongIsWritten | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
