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
- **a2**: #5425's layered song strings (the XML format), which plan a2 reads.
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
| CopiedCurveIsWrittenAgainstADetachedClipValue | a2: the layered string's writer (our save copies lane values, so nothing it writes can move during the write) |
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
| ReconcilingLoadedTempoDoesNotShiftSavedScalarOrNodes | a2: loading a #5425 song's tempo |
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

## midi_param_tests.cpp (a2's rows; Task 8 sorts the rest)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| LayeredStringSurvivesLoadAndVectorRelocation | ported (`upstream_5425_midi_spec`, a scene spec): "keeps a CC's wide clip value and its node through a load and the CCs made after it" |

## track_link_tests.cpp (a2's rows; Task 8 sorts the rest)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| AnUnreadableMidiValueLeavesItsCcAlone | ported (`upstream_5425_midi_spec`): "leaves a CC an unreadable string names alone" |
| AnOlderSongsCcIsSentOnTheFirstPlay | ported (`upstream_5425_midi_spec`): "sends an older song's CCs at the first play too" |
