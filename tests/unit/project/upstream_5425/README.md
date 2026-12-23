# #5425's parameter tests, ported

Upstream PR #5425 ("Refactor/ parameters") tests its parameter layers in `tests/unit/parameters/`. These specs port
each test whose subject this model has, as legs over the model's lanes with upstream's values. A leg is named, as the
model's specs are, by the behaviour it pins; the tables below pair each upstream test name with its leg. Where the
mechanism differs (#5425 binds `ClipParamValue` objects to baselines; the model keeps a lane's clip offset and its
owner's baseline apart and adds them when read), each leg asserts upstream's behaviour through the model's functions.

Source: `upstream-pr/5425` at `9bdd98940`, caught up to its rebased head `fc11877e8` (2026-12-12). #5425 is not merged; when it is, a2 re-checks this list against the merge
commit.

Each upstream test is in one of these places:

- **ported**: the spec and leg that port it.
- **a2**: #5425's layered song strings (the XML format), which plan a2 reads. a2 ported each of these; none is left here.
- **(b)**: layered editing, plan (b). Each of these is now ported (the spec and leg) or not ported (why); none is left here.
- **c-i**: preset saves moving the baselines, Reset Param Values and the song's baselines, plan (c)'s first half: the spec and leg that port it.
- **c-ii**: Track Link, its linked edits, clears and undo, and what a control shows, plan (c)'s second half. Each of these is now ported (the spec and leg) or not ported (why); none is left here.
- **#5459**: upstream main's automation view tests and fixes (`f5d832929`), which #5425's head is rebased on. Its rows
  for pads past a clip's end are ported with #5425's; the rest came with next's sync to upstream main 2516a216c, which
  carries #5459 itself, under their own names (`automation_edits_spec` and the `upstream_5459` specs).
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
| RebasedLinkedUndoRestoresTheEffectiveValue | ported (`upstream_5425_track_link_spec`): "RebasedLinkedUndoRestoresTheEffectiveValue" |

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
| UndoAndRedoSwapCurveOwnershipWithoutLosingScalarBinding | not ported: undo puts whole lane versions back (the lane store, `project::ParamLaneRecords`), and a lane has no binding to lose; `edit-undo-redo` covers it |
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
| UndoPreservesScalarOvershootAfterLinkedBaselineChange | ported (`upstream_5425_track_link_spec`): "UndoPreservesScalarOvershootAfterLinkedBaselineChange" |
| ReusingZeroPresetRouteDoesNotChangeDetachedAutomation | not ported: no shared zero-baseline slots; a route's baseline is keyed by its depth id |
| ReusingAZeroPresetSlotLeavesOtherZeroRoutesBound | not ported: as above |
| UndoPreservesAutomatedScalarOvershootAndRelativeNodes | ported (`upstream_5425_track_link_spec`): "UndoPreservesAutomatedScalarOvershootAndRelativeNodes" |
| LayeredStringRoundTripsSaturatedCurveAndScalar | ported (`upstream_layered_string_spec`): "keeps a clip value past 32 bits and each node's offset and interpolation" |
| LayeredStringUsesNarrowValuesUnlessTheyOverflow | ported (`upstream_layered_string_spec`): "reads a narrow value and a wide one" |
| LayeredStringReservesRoomForItsNodesAtOnce | ported (`upstream_layered_string_spec`): "holds exactly the nodes it read, room for no more" |
| LayeredStringOfWideOffsetsKeepsOnlyItsNodes | ported (`upstream_layered_string_spec`): "holds exactly its nodes when their offsets are wide" |
| LayeredStringCutShortKeepsOnlyTheNodesItRead | ported (`upstream_layered_string_spec`): "cut short by its read limit, holds only the nodes it read" |
| LayeredStringDropsNodesPastTheReadLimit | ported (`upstream_layered_string_spec`): "drops nodes at or past the read limit, keeping the clip value and the nodes before" |
| CloningPreservesUnclampedScalar | ported: "copying a lane keeps a clip value past the 32-bit range" |
| TempoClockClampsNegativeCurveWithoutDestroyingOffsets | not ported: tempo automation holds absolute tempos here (the spec's choice, #5425's own exception), so no clip value moves the curve below zero |
| SavingPresetRebasesClipsWithoutChangingScalarOrCurve | c-i (`preset_rebase_spec`): "the saved clip keeps its values, the others move"; c-i (`preset_baselines_spec`): "the saved clip keeps a value past the range" |
| TempoUndoAndRedoRestoreCoalescedScalarAndClockWithoutChangingCurve | not ported: tempo's undo is the song's own record, and its curve holds absolute tempos |
| LayeredStringReadsNoNodesWhenAutomationIsNotRead | ported (`upstream_layered_string_spec`): "reads no nodes with a read limit of zero, only the clip value" |
| LayeredStringsReadHexDigitsInEitherCase | ported (`upstream_layered_string_spec`): "reads hex digits in either case, and a character that is none is unsupported" |
| MalformedLayeredStringDoesNotChangeLoadedValue | ported (`upstream_layered_string_spec`): "is unsupported when cut short, of a later version, legacy or wide and cut" |
| PresetSaveRetainsSerializedValueWhileAutomationAdvances | c-i (`preset_rebase_spec`): "takes the values the file holds, though automation moved on" |
| SavingSongDoesNotCaptureOrChangePresetBaseline | c-i (`preset_rebase_spec`): "a song save moves no baseline" |
| LayeredStringSurvivesCableLoadAndClone | ported (`upstream_layered_string_spec`): "keeps a cable's clip value past 32 bits and its node's offset"; its cable (`upstream_5425_song_spec`, a scene spec): "keeps a cable's wide clip value and its node through a load and a copy" |
| PresetSaveSnapshotIndexesMultipleParametersAndKeepsLastWrittenValue | c-i (`preset_baselines_spec`): "keeps each owner's values written in any order, the last write of a param winning" |
| LayeredStringRetainsValuesBeyondEndpointDifferences | ported (`upstream_layered_string_spec`): "keeps a clip value and an offset far past any difference of two 32-bit values" |
| PackedNodeOffsetsRoundTripAndSaturate | ported (`RelativeParamNode` holds 63 bits where #5425's node holds 56; the limits are the model's): "a node's packed offset holds every value in its 63 bits and saturates at the limits" |
| LayeredStringStopsAtOffsetsBeyondNodeStorage | ported (`upstream_layered_string_spec`): "ends the curve at an offset past what it holds, keeping the clip value" |
| ReconcilingLoadedTempoDoesNotShiftSavedScalarOrNodes | ported (`upstream_5425_song_spec`): "keeps a #5425 song's saved tempo while it plays at the root's" and "keeps an automated tempo lane through our own save and load" |
| LinkedUndoKeepsWhatARebasedBaselineCannotHoldAsAnOffsetShift | ported (`upstream_5425_track_link_spec`), under our preset semantics (the saved set keeps its value, the others their offsets): "LinkedUndoKeepsWhatARebasedBaselineCannotHoldAsAnOffsetShift" |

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
| ControlReadDoesNotCreateMissingCCOrAllocateAutomation | ported (`track_link_display_spec`, in "#5425's display and read tests"): "ControlReadDoesNotCreateMissingCCOrAllocateAutomation" |
| ControlReadDistinguishesBaselineScalarAndAutomation | ported (`track_link_display_spec`), its baseline and clip-value reads: "under link the knob, the menu and MIDI Follow show the baseline while automation plays"; "unlinked they show the clip's own value"; not ported, its live read (the value the curve reached): play-position kernels the spec harness's stopped transport cannot drive |

## parameter_control_value_tests.cpp (7)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| ScalarReadsDoNotRequireAutomationOrAllocateCurveStorage | ported (`track_link_display_spec`): "under link the knob, the menu and MIDI Follow show the baseline while automation plays"; "unlinked they show the clip's own value" |
| AutomatedControlReadsChoosePresetClipOrLiveValue | ported (`track_link_display_spec`): "under link the knob, the menu and MIDI Follow show the baseline while automation plays"; "unlinked they show the clip's own value" (a read at a position, the automation there); (`control_layer_spec`): "an expression or arp lane is Live even linked"; not ported, its live read of the value playing: play-position kernels the spec harness's stopped transport cannot drive |
| ClipEditPreservesCurveAndLiveInterpolationState | ported (`layered_editing_spec`): "ClipEditPreservesCurve" (the interpolation state it keeps is the players', which read the lane) |
| ClipEditRetainsUnclampedCurveOvershoot | ported (`layered_editing_spec`): "ClipEditRetainsUnclampedCurveOvershoot" |
| PatchCableEditUsesSameScalarOperation | ported (`layered_editing_spec`): "PatchCableEditUsesSameScalarOperation" |
| EditingInterfaceUpdatesTheLiveParameterWithReadOnlyInspection | not ported: `AutoParam`'s read-only view and its node storage, upstream class mechanics |
| LiveParameterSerializationReportsTheWrittenValue | not ported: we never write #5425's format (the value the write reports feeds preset saves; our writers record the value they write, c-i's `preset_rebase_spec`: "takes the values the file holds, though automation moved on") |

The file's static_asserts (`AutoParam` hides its scalar restore, its curve representation and its node base, and
hands out its data read-only) are not ported: they pin `AutoParam`'s roles, a class this model's lanes
(`project::DocAutoParam`) do not share.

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
| APresetSavesARoutesStrengthAsHeard | c-i (`preset_rebase_spec`): "saves and records a route's strength as heard, past which its layers reach" |
| APresetRecordsADepthRouteOfARouteWithoutStrengthAtZero | c-i (`preset_rebase_spec`): "records a depth route of a route without strength at 0" |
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
| LinkedEditCreatesTheRouteInEveryClip | ported (`track_link_routes_spec`, in "#5425's route tests"): "LinkedEditCreatesTheRouteInEveryClip" |
| AnEditCreatingARouteInAFullClipShowsTooManyPatchCables | ported (`automation_differential_spec`): "opens no step and keeps the redo for a write whose cable the full mod matrix refuses"; (`cable_edits_spec`): "refuses a cable on a full set, leaving the set as it was" |
| ALinkedEditWithoutASharedStrengthSlotIsTooManyPatchCables | ported by its effect (no baseline table here: a track's nonzero routes count in every set lacking them), (`baselines_spec`): "fits a route while every set of the owner has a slot for it"; (`track_link_routes_spec`): "refuses a route a full clip has no slot for; a clear needs none" |
| AControlOfAMissingRouteLeavesItToTheLinkedEdit | ported (`track_link_routes_spec`): "reading a route the clip lacks under link makes no cable"; "a linked strength edit moves the route in every clip, creating nothing"; its region half, (`control_layer_spec`): "a region length is Region even linked" |
| AnOwnerWithoutKnobParametersLeavesNoCollection | not ported: a model-stack lookup's leftover collection, an engine mechanism |
| ALinkedEditNeedingAFullClipsSlotChangesNothingButClearingNeedsNone | ported (`track_link_routes_spec`, in "#5425's route tests"): "ALinkedEditNeedingAFullClipsSlotChangesNothingButClearingNeedsNone" |
| AnUnchangedSharedValueRestoresARouteAClipLacks | not ported: #5425 creates the route in each clip lacking it; here a linked edit creates no cable, a clip lacking a route playing its track's baseline (c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity"), so no clip is out of step for an unchanged value to restore |
| UndoingLinkedEditsLeavesNoRoutesInBackups | not ported: ParamManager backups; and #5425 creates the route in each clip lacking it; here a linked edit creates no cable, a clip lacking a route playing its track's baseline (c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity"), so its undo deletes none |
| EachUndoAndRedoRestoresThePolaritiesItsDeletionLeft | not ported: #5425 creates the route in each clip lacking it; here a linked edit creates no cable, a clip lacking a route playing its track's baseline (c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity"), so its undo deletes and its redo recreates none (the baseline's polarity through undo is "UndoingALinkedEditRestoresTheBaselinePolarity"); ParamManager backups |
| UndoingALinkedClearRestoresTheDeletedPolarities | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingALinkedClearRestoresTheDeletedPolarities" |
| UndoingALinkedClearDoesntGiveTheRouteToAClipWhichLackedIt | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingALinkedClearDoesntGiveTheRouteToAClipWhichLackedIt" |
| UndoingALinkedClearSucceedsWhenAClipWhichLackedTheRouteIsFull | not ported, the opposite pinned: a clip which lacked the route plays it again once the clear is undone, so a full one has no slot for it and the undo is refused (as a linked edit needing its slot is); `track_link_routes_spec`, "undoing a clear is refused where a clip which lacked the route has filled since" |
| RestoringAMissingRouteAtAnUnchangedStrengthIsUndoable | not ported: #5425 creates the route in each clip lacking it; here a linked edit creates no cable, a clip lacking a route playing its track's baseline (c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity"), so an unchanged strength restores nothing to undo |
| SavingAPresetWithoutARouteRemovesItFromBackups | c-i (`preset_baselines_spec`): "drops a cable at offset 0 whose route the save clears, and keeps an automated one" (every backed set of the owner, a backup's too); "erases a route not written, or written at 0" |
| SavingAPresetWhichReplacesARouteFitsAFullClip | c-i (`preset_baselines_spec`): "a route replaced fits a full clip" |
| SavingAPresetWhoseRouteAFullClipLacksIsTooManyPatchCables | c-i (`preset_rebase_spec`): "a route a full clip lacks refuses with nothing changed, the file saved"; c-i (`preset_baselines_spec`): "refuses a route a full clip lacks, changing nothing" |
| UndoingALinkedClearAfterItsBaselineSlotWasReused | not ported: no binding of a clip value to a baseline slot; a route's baseline is keyed by its depth id, so no later edit reuses a cleared route's; an undo where a full clip lacked the route is refused ("undoing a clear is refused where a clip which lacked the route has filled since") |
| UndoingAStrengthChangeThroughZeroRestoresPolarities | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingAStrengthChangeThroughZeroRestoresPolarities" |
| RestoringARouteAtAnUnchangedStrengthUpdatesTheActiveClip | not ported: #5425 creates the route in each clip lacking it; here a linked edit creates no cable, a clip lacking a route playing its track's baseline (c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity"), so an unchanged strength recreates no route for the engine to hear; the engine following a linked edit and its undo is "LinkedEditCreatesTheRouteInEveryClip" |
| SavingAPresetWhichZeroesARouteAndAddsAnotherFitsAFullClip | c-i (`preset_baselines_spec`): "a route zeroed frees a full clip's slot for a route added" |
| SavingARouteAtItsUnchangedStrengthGivesItToAClipWhichLacksIt | c-i (`preset_rebase_spec`), by its effect (a clip lacking a route plays its owner's): "a reset clip plays a route with the polarity the preset saved"; c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity" |
| RedoAfterAnUndoWithoutMemoryForASnapshotRestoresTheRoute | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| RestoringAPolarityUpdatesTheActiveClip | ported (`track_link_routes_spec`, in "#5425's route tests"): "RestoringAPolarityUpdatesTheActiveClip" |
| AMidiPresetSaveWithoutMemoryChangesNoBaseline | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| UndoingAnActionWhichSwappedRoutesInAFullClip | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingAnActionWhichSwappedRoutesInAFullClip" |
| UndoingALinkedClearRebindsARouteWhichKeptItsOffset | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingALinkedClearRebindsARouteWhichKeptItsOffset" (the slot it reclaims: no binding of a clip value to a baseline slot; a route's baseline is keyed by its depth id) |
| UndoWithoutMemoryForANoteStillDeletesACreatedRoute | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| AMidiCcLoadsAtItsClipValueSoItsFirstValueIsSent | ported (`upstream_5425_midi_spec`): "sends each automated CC at the first play after a load"; its start that cannot send: "keeps the first-play send for a start that cannot send" |
| AMidiPresetSaveWithoutMemoryForACcGivesItToNoClip | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| AMidiPresetSaveOfSeveralCcsWithoutMemoryGivesAClipNone | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| ALinkedMidiEditWithoutMemoryKeepsTheRedoHistory | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test (its undo half: (`track_link_ccs_spec`) "undo restores the CC baseline and keeps the created CCs") |
| AFullLoopEditOfAnAutomatedRouteLeavesOtherRoutes | ported (`layered_editing_spec`): "AFullLoopEditOfAnAutomatedRouteLeavesOtherRoutes" |
| ALinkedEditWithoutMemoryToPatchARouteKeepsEachClipsPatching | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| SavingAPresetGivesACreatedRouteTheSavedPolarity | c-i (`preset_baselines_spec`): "a route keeps the polarity written"; c-i (`preset_rebase_spec`): "a reset clip plays a route with the polarity the preset saved" |
| ARouteAClipCreatesFollowsTheBaselineOnlyWithTrackLink | not ported: a clip here plays its owner's route whether it holds it or not, linked or unlinked (c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity"), so #5425's unlinked half (a made route plays 0) is not the model's; its linked half, (`track_link_display_spec`): "a route the clip lacks shows its baseline and makes no cable, linked or not" |
| RecallingALinkedRouteRestoresItAtItsFullStrength | not ported: `recallLinkedRoute` recreates the route in each clip lacking it; #5425 creates the route in each clip lacking it; here a linked edit creates no cable, a clip lacking a route playing its track's baseline (c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity"), so there is nothing to recall |
| UndoingARouteSwapWithAFullBaselineTable | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingARouteSwapWithAFullBaselineTable" |
| ClearingARouteWithoutABaselineSlotNeedsNone | ported (`track_link_routes_spec`, in "#5425's route tests"): "ClearingARouteWithoutABaselineSlotNeedsNone" (every set full, there being no baseline table) |
| SavingAnInheritedMidiCCGivesItToClipsLackingIt | c-i (`preset_baselines_spec`): "gives each clip lacking a saved CC its entry at offset 0"; c-i (`preset_rebase_spec`): "a MIDI preset's CCs become the track's, and a clip lacking one gains it" |
| RedoingAResetRecreatesARouteAtItsBaseline | c-i (`reset_param_values_spec`): "undoes to the values and a removed cable with its polarity, and redoes the reset"; by its effect (a reset creates no route: the clip plays its owner's at its baseline), c-i (`preset_rebase_spec`): "a reset clip plays a route with the polarity the preset saved" |
| ResettingWithoutMemoryForTheBaselinesChangesNothing | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| ResettingToBaselinesTakenLateIsRefused | not ported: "baselines taken late" is #5425's state after a bind fails for memory; the model takes every owner's baselines at the load and has no late ones |
| ACloneTakesWhetherItsBaselinesMayBeLate | not ported: "baselines taken late" is #5425's state after a bind fails for memory; the model takes every owner's baselines at the load and has no late ones |
| UndoingALinkedEditAfterAFailedBindRestoresTheClipValue | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test; "baselines taken late" is #5425's state after a bind fails for memory, and the model takes every owner's baselines at the load |
| APresetSaveAllowsResettingToBaselinesTakenLate | not ported: "baselines taken late" is #5425's state after a bind fails for memory; the model takes every owner's baselines at the load and has no late ones |
| UndoingAResetWithoutMemoryRemovesTheRouteOrFails | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| UndoingAResetWithoutMemoryRestoresADeletedRouteOrFails | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| UndoingAResetWithoutASlotForADeletedRouteIsRefused | not ported: the model's undo restores the set whole, its cables with it, needing no slot |
| UndoingAResetWhichExchangedRoutesInAFullClip | c-i (`reset_param_values_spec`), by its effect (undo restores the set whole, its cables with it): "undoes to the values and a removed cable with its polarity, and redoes the reset" |
| RedoingAResetWithoutMemoryDeletesTheRouteOrFails | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| RedoingAResetWithoutASlotForTheRouteIsRefused | not ported: a reset creates no route in the model (a clip plays its owner's routes without holding them), so its redo needs no slot |
| TemplateRoutesMustAllFitInEveryLinkedClip | not ported: no sound templates in this tree (#5379/#5403 are on the list of main's features to port); the template port takes them |
| TemplateRoutesMustAllHaveSharedStrengthSlots | not ported: no sound templates in this tree (#5379/#5403 are on the list of main's features to port); the template port takes them |
| WritingZeroOverTheWholeLoopReportsTheRouteGone | ported (`layered_editing_spec`): "WritingZeroOverTheWholeLoopReportsTheRouteGone" |
| RecordingIntoAShortLoopLeavesOtherRoutes | not ported: it needs a live recording transport over a 3-tick loop, which no rig here drives; the order it guards (the value in place before the route's deletion is notified) is `delete_automation`'s, which AFullLoopEditOfAnAutomatedRouteLeavesOtherRoutes goes through |
| PastingACurvePastTheRangeKeepsItsShape | ported (`upstream_layered_edits_spec`): "PastingACurvePastTheRangeKeepsItsShape" |
| ClearingARouteWithoutMemoryKeepsOtherRoutes | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| RecallingARouteWithoutMemoryCreatesItInNoClip | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| SavingAPresetWithoutMemoryForPatchingChangesNothing | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| LoadingSynthBaselinesWithoutMemoryFails | not ported: the tables are `std::map`s, which take no allocator the host can fail at one size; a load that runs out of memory is "fails the load when a curve cannot be held" |
| DeletingCablesWithReservedPatchingCantFail | not ported: ParamManager backups and patching-memory reservation (engine allocation) |
| HoldingARegionKeepsItsValuePastTheRange | ported (`upstream_layered_edits_spec`): "HoldingARegionKeepsItsValuePastTheRange"; the editor's pins (`automation_edits_spec`): "pins a pad's neighbour at the whole value the curve has there, past the range (#5425)" |
| HoldingARegionKeepsTheLiveValuePastTheRange | ported (`upstream_layered_edits_spec`): "HoldingARegionKeepsTheLiveValuePastTheRange, the stored step's half"; the live value's half not ported: the players read the lane, holding no value of their own |
| ARegionWriteRampsOnlyWhenAsked | ported (`upstream_layered_edits_spec`): "ARegionWriteRampsOnlyWhenAsked" |
| TrimmingACurveToOneNodeKeepsItsValue | ported (`upstream_layered_edits_spec`): "TrimmingACurveToOneNodeKeepsItsValue, the trim's half"; the undo's half is the step's lane snapshot (`param_by_address_spec`'s undo legs) |
| ARoutesKnobShowsTheStrengthPlayed | ported by its effect (`param_layers_model_spec`): "plays a cable's depth within the knob's ends, however far its clip value goes past them" |
| ARouteClearedDuringASongSaveKeepsItsDepthRoutes | not ported: we never write #5425's format (edits arriving during its song write) |
| DuplicatingAClipKeepsTheDepthCurveOfAClearedRoute | ported (`track_link_dormant_spec`): "DuplicatingAClipKeepsTheDepthCurveOfAClearedRoute" |
| ADepthRouteDeletedDuringASongSaveIsntSaved | not ported: we never write #5425's format (edits arriving during its song write) |
| DoublingAClipRepeatsTheDepthCurveOfAClearedRoute | ported (`track_link_dormant_spec`): "DoublingAClipRepeatsTheDepthCurveOfAClearedRoute" |
| RestoringARouteDuringPlaybackPlaysItsDepthAutomation | ported (`track_link_dormant_spec`): "RestoringARouteDuringPlaybackPlaysItsDepthAutomation: restoring the route plays the dormant curve" |
| PastingOverEveryNodeKeepsTheCurrentValue | ported (`upstream_layered_edits_spec`): "PastingOverEveryNodeKeepsTheCurrentValue" |
| UndoingARecreatedRouteWithoutMemoryRemovesItOrFails | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| UndoingTwoLinkedClearsWithoutMemoryRestoresBothOrNeither | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| AnUndoRefusedForMemoryKeepsTheHistory | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test (an undo refused for want of a slot keeping the history is "UndoingALinkedClearWithoutASlotForTheRouteIsRefused") |
| RestoringARouteDuringPlaybackTakesItsDepthUpFromThePlayPosition | not ported: play-position kernels the spec harness's stopped transport cannot drive (the restored controller's runtime lane reads its doc curve, so no take-up state exists to be wrong) |
| ABackedUpManagersCollectionsCountAsPresentForUndo | not ported: ParamManager backups and patching-memory reservation (engine allocation) |
| AConsequenceHearsItsActionFinishRevertingInEachDirection | not ported: the ordering of #5425's undo consequences |
| ARouteALinkedEditCreatesTakesTheMenusPolarityInEveryClip | ported (`track_link_routes_spec`, in "#5425's route tests"): "ARouteALinkedEditCreatesTakesTheMenusPolarityInEveryClip" |
| ARouteALinkedEditCreatesTakesTheEditedRoutesPolarity | ported (`track_link_routes_spec`, in "#5425's route tests"): "ARouteALinkedEditCreatesTakesTheEditedRoutesPolarity" |
| UndoingALinkedClearWithoutASlotForTheRouteIsRefused | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingALinkedClearWithoutASlotForTheRouteIsRefused" |
| ShiftingAClipMovesARestoredDormantCurveOnce | ported (`track_link_dormant_spec`): "ShiftingAClipMovesARestoredDormantCurveOnce" |
| ALinkedClearWithoutMemoryDeletesTheRouteEverywhereOrNowhere | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| TheFirstLinkedEditMovesARouteAClipCreatedOnItsOwn | ported (`track_link_routes_spec`, in "#5425's route tests"): "TheFirstLinkedEditMovesARouteAClipCreatedOnItsOwn" |
| RestoringARouteBetweenEventsTakesItsDepthUpFromTheLivePosition | not ported: play-position kernels the spec harness's stopped transport cannot drive (the restored controller's runtime lane reads its doc curve, so no take-up state exists to be wrong) |
| UndoingALinkedClearWithoutARouteSnapshotOrASlotIsRefused | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test; its refusal without a slot is "UndoingALinkedClearWithoutASlotForTheRouteIsRefused" |
| RecallingARouteGivesItTheEditedRoutesPolarity | not ported: `recallLinkedRoute` recreates the route in each clip lacking it; #5425 creates the route in each clip lacking it; here a linked edit creates no cable, a clip lacking a route playing its track's baseline (c-i (`cable_edits_spec`): "plays its owner's route though the clip lacks it, with the route's polarity") |
| UndoingALinkedClearWithoutASharedStrengthSlotIsRefused | ported in kind: no baseline table to fill, but an undone clear needs a slot in every set that plays the route again, a full clip lacking it refusing the undo; `track_link_routes_spec`, "undoing a clear is refused where a clip which lacked the route has filled since" |
| UndoingARouteSwapCountsTheSlotAnUnsnapshottedClearFrees | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| RecordingIntoTheArrangementCopiesAClipValuePastItsRangeWhole | ported (`track_link_dormant_spec`, in "an arrangement repeat copies a value a shared-baseline change pushed past its range whole"): "RecordingIntoTheArrangementCopiesAClipValuePastItsRangeWhole" |
| ArrangementRepeatCopiesAnAutomatedValuePastItsRangeWhole | ported (`track_link_dormant_spec`, in "an arrangement repeat copies a value a shared-baseline change pushed past its range whole"): "ArrangementRepeatCopiesAnAutomatedValuePastItsRangeWhole" |
| ResetRecreatesARouteWithThePolarityThePresetSaved | c-i (`preset_rebase_spec`): "a reset clip plays a route with the polarity the preset saved" |
| RedoLeavesARouteAFailedResetNeverCreated | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| ResetUndoRestoresADeletedRoutesPolarityAfterTheDefaultChanges | c-i (`reset_param_values_spec`): "undoes to the values and a removed cable with its polarity, and redoes the reset" (undo restores the cable as it was; it reads no default polarity) |
| SampleTemplateFitCountsTheRoutesALateBindCaptures | not ported: no sound templates in this tree (#5379/#5403 are on the list of main's features to port); the template port takes them; and a failed bind is an allocation failure |
| ResetRedoRecreatesARouteWithThePolarityTheResetGaveIt | c-i (`preset_rebase_spec`), by its effect (a reset creates no route, so its redo reads no default polarity: the clip plays the route baseline's): "a reset clip plays a route with the polarity the preset saved" |
| ArrangementRepeatWithoutTheAutomationCopiesTheWholeValueUnderIt | not ported: a take's player keeps the played values (`TrackPlayer::keep`), not a param copy |
| AnAutomatedArrangementRepeatTakesTheValueAnUnautomatedSourcePlays | not ported: a take's player keeps the played values (`TrackPlayer::keep`), not a param copy |
| ResetWithoutMemoryToRemoveARouteChangesNothing | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| ATemplateAddingNoRoutesBindsTheBaselinesItsEditsNeed | not ported: no sound templates in this tree (#5379/#5403 are on the list of main's features to port); the template port takes them; and a failed bind is an allocation failure |
| ResetRecreatesALinkedMenuRouteWithTheMenusPolarity | ported (`track_link_routes_spec`, in "#5425's route tests"): "ResetRecreatesALinkedMenuRouteWithTheMenusPolarity" |
| ALinkedEditRecreatesARouteWithItsBaselinesPolarity | ported (`track_link_routes_spec`, in "a route the edit creates"): "takes the baseline's from a knob, which offers none, a clear having kept it" |
| ResetUndoRestoresAZeroStrengthRouteItDeleted | c-i (`reset_param_values_spec`): "undoes the removal of a route the clip held at no strength" |
| AResetWhichFailsBeforeChangingAnythingKeepsTheRedoHistory | c-i (`reset_param_values_spec`): "keeps what there is to redo when it refuses" |
| ASongKeepsThePolarityOfEachRoutesBaseline | c-i (`cable_edits_spec`): "saves no route the clip lacks, and plays it again after a load" (its polarity with it) |
| AResetRecordsAnAutomatedParametersClipValueAlone | c-i (`baselines_spec`): "zeroes each clip offset, keeping nodes"; c-i (`reset_param_values_spec`): "undoes to the values and a removed cable with its polarity, and redoes the reset" |
| AClipValueEditRecordsTheValueAlone | ported (`layered_editing_spec`): "AClipValueEditRecordsTheValueAlone" |
| UndoingAResetOfTheAutomatedSongTempoKeepsItsTempos | c-i (`baselines_spec`): "moves an automated tempo's clip value to its baseline, keeping its tempos" (undo restores the set whole) |
| APresetSaveShiftsAnEarlierClipValueEditsRecord | c-i (`preset_rebase_spec`): "an earlier edit's undo lands on the new baseline"; "undoing the saved clip's earlier edit gives back the value it had" |
| UndoingAClipValueEditWhichDeletedARouteRecreatesIt | ported (`layered_editing_spec`): "UndoingAnEditWhichDeletedARouteRestoresItsPolarity" (the undo recreates the route, with its polarity) |
| AnArrangementRepeatStartsWhereTheLastOneEnded | not ported: a take's player keeps the played values (`TrackPlayer::keep`), not a param copy |
| UndoingALinkedEditRestoresTheBaselinePolarity | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingALinkedEditRestoresTheBaselinePolarity" |
| ASongSaveKeepsEachRoutesStrengthAndPolarityTogether | not ported: we never write #5425's format (edits arriving during its song write) |
| UndoingAnEditWhichDeletedARouteRestoresItsPolarity | ported (`layered_editing_spec`): "UndoingAnEditWhichDeletedARouteRestoresItsPolarity" |
| AResetChangingNoRouteNeedsNoPatchingMemory | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| ReorderedBaselineFieldsKeepRoutePolarities | ported (`upstream_5425_song_spec`): "reads a route's polarity whichever table comes first" |
| ALiveInputUpdatesOnlyItsOwnResolvedValue | not ported: no render-value cache or value versions |
| ALiveInputToARouteUpdatesOnlyItsOwnResolvedStrength | not ported: no render-value cache or value versions |
| AResetDeletingARouteRecordsOnlyItsValue | not ported: #5425's undo record holds each route's value; the model's reset step holds the set whole (c-i (`reset_param_values_spec`): "undoes to the values and a removed cable with its polarity, and redoes the reset" pins the effect) |
| UndoingAStrengthEditLeavesAPolaritySavedSince | ported (`track_link_routes_spec`, in "#5425's route tests"): "UndoingAStrengthEditLeavesAPolaritySavedSince" |
| RedoWithoutARouteSnapshotGivesCreatedRoutesTheChosenPolarity | not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| MidiFollowTracksTheValuePlayingDuringPlayback | not ported: play-position kernels the spec harness's stopped transport cannot drive (the value playing, unlinked, which this plan leaves as it was) |
| AFollowingControllerMovesTheCurveByItsOwnMovement | ported (`layered_editing_spec`): "AFollowingControllerMovesTheCurveByItsOwnMovement" |
| MidiFollowShowsTheSharedBaselineWithTrackLink | ported (`track_link_display_spec`, in "#5425's display and read tests"): "MidiFollowShowsTheSharedBaselineWithTrackLink"; (`track_link_display_spec`): "under link the knob, the menu and MIDI Follow show the baseline while automation plays" |
| ATemplateChangingNoCableNeedsNoPatchingMemory | not ported: no sound templates in this tree (#5379/#5403 are on the list of main's features to port); the template port takes them |
| ATemplateWithoutCableSlotsShowsTooManyPatchCables | not ported: no sound templates in this tree (#5379/#5403 are on the list of main's features to port); the template port takes them |
| ATemplateWhoseCablesAreAllThereNeedsNoPatchingMemory | not ported: no sound templates in this tree (#5379/#5403 are on the list of main's features to port); the template port takes them |
| ASampleTemplateReservesThePatchingOfEveryClip | not ported: no sound templates in this tree (#5379/#5403 are on the list of main's features to port); the template port takes them |
| AFailedLinkedEditShowsTheStrengthTheRouteHas | ported (`track_link_display_spec`): "a refused linked edit shows the strength the route has" |
| AnEditWhichDeletedARouteShowsZero | ported (`track_link_display_spec`), linked: "an edit which deleted a route shows zero" (unlinked, a clip holding no route of a zero baseline shows no value, which a learned knob reads as one to make) |
| DeletingArrangerTimeKeepsTheStepBeforeTheCut | ported (`upstream_layered_edits_spec`): "DeletingArrangerTimeKeepsTheStepBeforeTheCut" |
| ALinkedEditDuringASongSaveKeepsClipsSavedTogether | not ported: we never write #5425's format (edits arriving during its song write) |
| AnUnreadableMidiValueLeavesItsCcAlone | ported (`upstream_5425_midi_spec`): "leaves a CC an unreadable string names alone" |
| NudgingAStepOverTheLoopEndOntoTheOtherKeepsItsValue | ported (`upstream_layered_edits_spec`): "NudgingAStepOverTheLoopEndOntoTheOtherKeepsItsValue" |
| AnOlderSongsCcIsSentOnTheFirstPlay | ported (`upstream_5425_midi_spec`): "sends an older song's CCs at the first play too" |
| ALinkedClearDuringASongSaveKeepsTheRouteInEveryClip | not ported: we never write #5425's format (edits arriving during its song write) |
| ASongSaveKeepsEachBaselineSlotsRoute | not ported: we never write #5425's format (edits arriving during its song write) |
| AFollowingControllerSettingTheSameValueAgainChangesNothing | ported (`layered_editing_spec`): "AFollowingControllerSettingTheSameValueAgainChangesNothing" |
| MidiFollowShowsAClipNotPlayingAtItsClipValue | ported (`track_link_display_spec`, in "#5425's display and read tests"): "MidiFollowShowsAClipNotPlayingAtItsClipValue" |
| ASongSaveKeepsARoutesStrengthAndPolarityAsTheyWere | not ported: we never write #5425's format (edits arriving during its song write) |
| DeletingArrangerTimeOverEveryStepKeepsTheValueAfterTheCut | ported (`upstream_layered_edits_spec`): "DeletingArrangerTimeOverEveryStepKeepsTheValueAfterTheCut" |
| DeletingArrangerTimeThroughTheLastStepKeepsTheValueAfterTheCut | ported (`upstream_layered_edits_spec`): "DeletingArrangerTimeThroughTheLastStepKeepsTheValueAfterTheCut" |
| RecordingAutomationLeavesOtherCollectionsResolved | not ported: no render-value cache or value versions |
| AHeldRampFollowsTheCurveThroughEditsWithoutAllocating | not ported: no held ramp in a collection: the players step the published lanes (`lane_play`) |
| AVerifyBuildCatchesAHeldRampSteppingOffItsCurve | not ported: no held ramp in a collection: the players step the published lanes (`lane_play`) |
| ACloneOfAnAutomatedSetTicksWithoutAllocating | not ported: no held ramp in a collection: the players step the published lanes (`lane_play`) |
| ANodeEventLeavesTheBaselineUnread | not ported: no cached evaluation base; a lane reads its baseline from the model |
| ADeletedRoutesSlotLetsGoOfItsBaseline | not ported: no binding of a clip value to a baseline slot; a route's baseline is keyed by its depth id |
| ALinkedEditOfAFixedParameterBindsNoBoundClip | ported (`upstream_5425_track_link_spec`), by its effect (no binding here: clips read baselines by owner): "ALinkedEditOfAFixedParameterBindsNoBoundClip"; its route half, (`track_link_routes_spec`): "a linked strength edit moves the route in every clip, creating nothing" |
| DeletingArrangerTimeKeepsARampRunningIntoTheCut | ported (`upstream_layered_edits_spec`): "DeletingArrangerTimeKeepsARampRunningIntoTheCut" |
| AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit | ported (`track_link_ccs_spec`, in "#5425's MIDI tests"), its leg with room: "AMidiGoldKnobLeavesACcTheClipLacksToTheLinkedEdit"; its leg without room not ported: a failed allocation is #5425's path (its allocator fails on cue); the model holds baselines and sets in std containers, with no recoverable allocation failure to test |
| DeletingArrangerTimeKeepsBothPassagesAsTheyPlayed | ported (`upstream_layered_edits_spec`): "DeletingArrangerTimeKeepsBothPassagesAsTheyPlayed, with memory"; the half without memory not ported: the harness cannot fail an allocation, and the kernel's nodes are a `std::vector` |
| DeletingArrangerTimeAddsNoNodeItDoesntNeed | ported (`upstream_layered_edits_spec`): "DeletingArrangerTimeAddsNoNodeItDoesntNeed, with memory"; the half without memory not ported, as above |
| UndoingAnArrangerInsertRestoresTheFadeItStretched | ported (`upstream_layered_edits_spec`): "UndoingAnArrangerInsertRestoresTheFadeItStretched"; the undo itself (`arrangement_edits_spec`): "undoing inserted time moves the song's automation back, a fade it stretched playing as before (#5425)" |
| MidiInputDuringASongSaveEndsAsAfterIt | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AClearSentDuringASongSaveAfterAFailedBindRemovesTheRoute | not ported: we never write #5425's format (edits arriving during its song write) |
| MidiInputHandledAfterASongSaveIsRecordedForUndo | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| MidiInputPastWhatASongSaveKeepsIsDroppedAndReported | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| ALinkedEditReachingTheSetterDuringASongSaveIsRefused | not ported: we never write #5425's format (edits arriving during its song write) |
| EveryControlShowsWhatATurnEditsOrTheValuePlaying | ported (`track_link_display_spec`), its clip-value and position reads: "unlinked they show the clip's own value"; (`track_link_display_spec`, in "#5425's display and read tests"): "MidiFollowShowsAClipNotPlayingAtItsClipValue"; not ported, its read of the value playing: play-position kernels the spec harness's stopped transport cannot drive |
| ARouteTheClipLacksShowsTheValueATurnEdits | ported (`track_link_display_spec`): "a route the clip lacks shows its baseline and makes no cable, linked or not" |
| ShowingARouteTheClipLacksLeavesItsSlotFree | ported (`track_link_display_spec`, in "#5425's display and read tests"): "ShowingARouteTheClipLacksLeavesItsSlotFree" |
| AnEditRecordingAutomationDuringASongSaveAppliesAtOnce | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AControllerRecordedDuringASongSaveKeepsItsTicks | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| ARecordingClipsEditIsntMadeAgainOnceTheSongIsWritten | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AnEditRecordedDuringASongSaveHasUndo | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| ARecordedEditWithoutMemoryForItsAutomationSetsTheClipsValue | not ported: the harness cannot fail an allocation (no allocation-failure hook in `tests/`) |
| ACCLearnedToACommandIsntOfferedToParameters | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AnMPEMemberChannelsCCIsntOfferedToLearnedParameters | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| PitchBendLearnedToAParameterWaitsForASongWrite | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| APitchBendARecordingClipTookIsntMadeAgainOnceTheSongIsWritten | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |

## instrument_input_tests.cpp (52)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| ASynthPassesALearnedCCToItsSound | ported (`learned_dispatch_characterisation_spec`): "moves the song, then each playing output with an active clip, its own knob before its rows, rows in note-row order" |
| APatchCableRecreatedFromItsMenuHasThePolarityItShows | ported (`menu_source_press_spec`): "APatchCableRecreatedFromItsMenuHasThePolarityItShows" (our strength page keeps a zero-depth cable where #5425 removes and remakes it) |
| AKitPassesALearnedCCToItsOwnKnobsAndItsDrums | ported (`learned_dispatch_characterisation_spec`): "moves the song, then each playing output with an active clip, its own knob before its rows, rows in note-row order" (the kit, rowB and rowA) |
| TheAutomationEditorsRightEncoderLeavesAClipAloneOnAPadPastItsEnd | ported (`automation_edits_spec`): "TheAutomationEditorsRightEncoderLeavesAClipAloneOnAPadPastItsEnd" (was ...OnTwoPadsPastItsEnd) |
| AnAudioOutputPassesALearnedCCToItsKnobs | ported (`learned_dispatch_characterisation_spec`): "moves the song, then each playing output with an active clip, its own knob before its rows, rows in note-row order" (the audio track) |
| ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown | ported (`layered_editing_spec`): "ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown" |
| EveryInstrumentsLearnedEditWaitsForASongWriteAndIsMadeOnce | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| EveryInstrumentPassesLearnedPitchBendOn | ported (`learned_spec`): "offers a bend to each playing output's knobs and rows, and to no output that does not play or MIDI track"; (`learned_dispatch_characterisation_spec`): "maps the 14-bit value to (v << 18) - 2^31, with no takeover"; the song-write wait not ported, as above |
| AKitPassesLearnedPitchBendToADrumsRow | ported (`learned_dispatch_characterisation_spec`): "writes a kit row's learned bend to the row's own param, as its CC does, the kit's untouched" |
| MidiFollowTurnsTheCurrentClipsParameter | ported (`midi_follow_spec`): "moves the param a synth's CC names, in one undo step, and marks no instrument edited" |
| MidiFollowRecordsArrangementAutomationIntoTheTake | ported (`midi_follow_spec`): "writes a held step region into the take, the region read before the clone" |
| AMidiFollowFaderMovedAndReturnedDuringASongWriteEndsWhereItBegan | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| EachMidiFollowTrackChannelTurnsOneOutput | not ported: MIDI Follow's per-track channels are outside layered editing, and no spec here drives them yet (a gap, not a refusal) |
| AHorizontalMenuLeavesARefusedCableEditsErrorShowing | ported (`menu_horizontal_controls_spec`): "AHorizontalMenuLeavesARefusedCableEditsErrorShowing" (unlinked; the linked half is `track_link_routes_spec`'s "a refused linked edit shows too many patch cables") |
| AGoldKnobCreatesARouteTheSoundLacksOnlyWhenTurned | ported (`knob_writes_spec`): "makes a cable the sound lacks, with its source's default polarity" (its read before the turn makes none) |
| TheAutomationEditorCreatesARouteOnlyForAnEdit | ported (`automation_edits_spec`): "TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites" (the lane shows the route at depth 0 and makes none until a write) |
| PerformanceViewsSelectEncoderStepsAnAutomatedEffectOnEachDetent | ported (`layered_editing_spec`): "PerformanceViewsSelectEncoderStepsAnAutomatedEffectOnEachDetent" |
| TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites | ported (`automation_edits_spec`): "TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites" (b4927298f's form: a press past the end, then the right of two pads once the clip is shortened under it) |
| ALearnedKnobCreatesARouteOnlyOnceItPicksItsValueUp | ported (`learned_dispatch_characterisation_spec`): "ALearnedKnobCreatesARouteOnlyOnceItPicksItsValueUp" |
| SelectingAPadOfARouteTheClipLacksAuditionsTheClipsOtherAutomation | ported (`automation_edits_spec`): "SelectingAPadOfARouteTheClipLacksAuditionsTheClipsOtherAutomation" |
| RedoingALearnedKnobsNewRouteRestoresItsPolarity | ported (`layered_editing_spec`): "RedoingALearnedKnobsNewRouteRestoresItsPolarity" |
| ARecordingSynthsEditIsntMadeAgainForAKitWhichWaited | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AKnobTurnedAsACountInEndsDuringASongWriteIsMadeOnce | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| ATempoKnobTurnedAsACountInEndsDuringASongWriteRecordsNothing | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AClipDisarmedDuringASongWriteIsntEditedAgain | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AMidiFollowEchoIgnoredDuringASongWriteIsntTakenForAnEditLater | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AnEditWaitingForAClipIsMadeBeforeTheClipRecordsDuringASongWrite | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AnArrangementTakesFirstEditIsntMadeAgainForAKitWhichWaited | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AnInstrumentsOwnUseOfACCIsntRepeatedForAnEditWhichWaited | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| MidiFollowsPassToTheInstrumentIsntRepeated | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AMidiFollowTrackChannelsPassToTheInstrumentIsntRepeated | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AMidiFollowTrackMuteIsntRepeatedForAnEditWhichWaited | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AMidiFollowTrackSoloIsntRepeatedForAnEditWhichWaited | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers | not ported: MIDI input held while #5425's song write runs; we never write #5425's format |
| ANewInstrumentsParametersAreBoundToItsBaselines | not ported: #5425 binds a clip's `ClipParamValue`s to its owner's baselines; the model keeps no binding, a lane reading its owner's baseline when read; the nearest leg (`param_layers_model_spec`): "takes a synth's baselines from its clipless set and makes each clip an offset" |
| ADeletedKitRowsDrumGetsItsParametersBack | not ported: #5425 binds a clip's `ClipParamValue`s to its owner's baselines; the model keeps no binding, a lane reading its owner's baseline when read; no leg here yet gives a deleted row's drum a row again and reads its params (a gap) |
| ARowInAnotherClipIsBoundToTheSameDrum | the linked half ported (`track_link_params_spec`): "a kit row turn moves that drum in every kit clip"; the unlinked half not ported: #5425 binds a clip's `ClipParamValue`s to its owner's baselines; the model keeps no binding, a lane reading its owner's baseline when read |
| AClipMadeForAnInstrumentTakesTheParametersADeletedClipLeft | not ported: #5425 binds a clip's `ClipParamValue`s to its owner's baselines; the model keeps no binding, a lane reading its owner's baseline when read; the nearest leg (`param_layers_model_spec`): "keeps a deleted last clip's values in the clipless set" |
| AnInstrumentIsReplacedInASongWhichGoesOn | ported (`mapping_writers_spec`): "keeps a track's input and knobs through a preset change"; (`track_link_spec`): "carries the flag over an instrument replace" |
| APadPastAClipsEndPressedWhileOneInItIsHeldIsIgnored | ported (`automation_edits_spec`): "APadPastAClipsEndPressedWhileOneInItIsHeldIsIgnored" (#5459) |
| APadInAClipPressedWhileOnePastItsEndIsHeldIsSelectedAlone | ported (`automation_edits_spec`): "APadInAClipPressedWhileOnePastItsEndIsHeldIsSelectedAlone" (#5459) |
| APadPastAClipsEndPressedInPadSelectionModeIsIgnored | ported (`automation_edits_spec`): "APadPastAClipsEndPressedInPadSelectionModeIsIgnored" (#5459); and "a kit row longer than its clip takes pads to the row's end" |
| ShorteningAClipShowsTheLeftOfTwoSelectedPadsAlone | ported (`automation_edits_spec`): "ShorteningAClipShowsTheLeftOfTwoSelectedPadsAlone" (#5459, with the main sync 2516a216c) |
| AHorizontalTurnWhileTwoPadsAreHeldKeepsThemSelected | ported (`automation_edits_spec`): "AHorizontalTurnWhileTwoPadsAreHeldKeepsThemSelected" (#5459, with the main sync 2516a216c) |
| ATurnThatScrollsNothingKeepsTwoSelectedPads | ported (`automation_edits_spec`): "ATurnThatScrollsNothingKeepsTwoSelectedPads" (#5459, with the main sync 2516a216c) |
| ShiftingTheAutomationKeepsTwoSelectedPadsShowingTheirNewValues | ported (`automation_edits_spec`): "ShiftingTheAutomationKeepsTwoSelectedPadsShowingTheirNewValues" (#5459, with the main sync 2516a216c) |
| ShiftingTheAutomationShowsTheValueShiftedUnderASelectedPad | ported (`automation_edits_spec`): "ShiftingTheAutomationShowsTheValueShiftedUnderASelectedPad" (#5459, with the main sync 2516a216c) |
| ScrollingShowsTheStepUnderTheSelectedPad | ported (`automation_edits_spec`): "ScrollingShowsTheStepUnderTheSelectedPad" (#5459, with the main sync 2516a216c) |
| APadOfTwoSelectedTappedShowsItsValueAsOneSelectedAlone | ported (`automation_edits_spec`): "APadOfTwoSelectedTappedShowsItsValueAsOneSelectedAlone" (#5459, with the main sync 2516a216c) |
| TurningOneEndOfTwoSelectedPadsLeavesTheOther | ported (`automation_edits_spec`): "TurningOneEndOfTwoSelectedPadsLeavesTheOther" |
| ADrumsStutterRateTurnIsUndoneAndRedone | ported (`mod_knobs_spec`): "ADrumsStutterRateTurnIsUndoneAndRedone" |
| StutterRateTurnedWhileRecordingIsAutomated | ported (`mod_knobs_spec`): "records a stutter-rate turn while recording, as it does any param's"; the drum's: "records a drum's stutter-rate turn while recording" |

## automation_region_tests.cpp (1)

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| OneWriteSetsARegionWhoseEndNodeMovesTheNodes | ported (`upstream_layered_edits_spec`): "OneWriteSetsARegionWhoseEndNodeMovesTheNodes" (the storage-moved check is `AutoParam`'s mechanism, not ported) |

## automation_view_tests.cpp (80)

New at `fc11877e8`: #5459's automation view tests, with #5425's rows for the editor's value on stop and start and
for paste past a clip's end.

| Upstream test | Where (for a ported one, its leg) |
|---|---|
| AParameterWithoutAutomationShowsDimly | ported (`editor_basics_spec`): "AParameterWithoutAutomationShowsDimly" (#5459, with the main sync 2516a216c) |
| APadSetsItsStepToItsRowsValue | ported (`editor_basics_spec`): "APadSetsItsStepToItsRowsValue" (#5459, with the main sync 2516a216c) |
| TwoPadsInAColumnSetItsStepBetweenThem | ported (`editor_basics_spec`): "TwoPadsInAColumnSetItsStepBetweenThem" (#5459, with the main sync 2516a216c) |
| ARoutesPadsRunFromMinusFiftyToFifty | ported (`editor_basics_spec`): "ARoutesPadsRunFromMinusFiftyToFifty" (#5459, with the main sync 2516a216c) |
| ALongPressRampsSmoothlyWithInterpolation | ported (`editor_basics_spec`): "ALongPressRampsSmoothlyWithInterpolation" (#5459, with the main sync 2516a216c) |
| ALongPressStepsWithoutInterpolation | ported (`editor_basics_spec`): "ALongPressStepsWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AGoldKnobTurnsAHeldPadsStep | ported (`editor_basics_spec`): "AGoldKnobTurnsAHeldPadsStep" (#5459, with the main sync 2516a216c) |
| ALongPressesGoldKnobsTurnItsEnds | ported (`editor_basics_spec`): "ALongPressesGoldKnobsTurnItsEnds" (#5459, with the main sync 2516a216c) |
| AGoldKnobTurnsEveryStepOfAParameterWithoutAutomation | ported (`editor_basics_spec`): "AGoldKnobTurnsEveryStepOfAParameterWithoutAutomation" (#5459, with the main sync 2516a216c) |
| PadSelectionModesShortcutEntersAndLeavesIt | ported (`editor_basics_spec`): "PadSelectionModesShortcutEntersAndLeavesIt" (#5459, with the main sync 2516a216c) |
| APadInPadSelectionModeSelectsItsStep | ported (`editor_basics_spec`): "APadInPadSelectionModeSelectsItsStep" (#5459, with the main sync 2516a216c) |
| ALongPressInPadSelectionModeSelectsTwoPads | ported (`editor_basics_spec`): "ALongPressInPadSelectionModeSelectsTwoPads" (#5459, with the main sync 2516a216c) |
| ShiftingMovesOnlyTheShownParametersAutomation | ported (`editor_basics_spec`): "ShiftingMovesOnlyTheShownParametersAutomation" (#5459, with the main sync 2516a216c) |
| ShiftingTheSongsAutomationWrapsRoundTheArrangement | ported (`editor_basics_spec`): "ShiftingTheSongsAutomationWrapsRoundTheArrangement" (#5459, with the main sync 2516a216c) |
| LearnAndAGoldKnobsPressCopyAndPasteAutomation | ported (`editor_basics_spec`): "LearnAndAGoldKnobsPressCopyAndPasteAutomation" (#5459, with the main sync 2516a216c) |
| LearnAndTheHorizontalEncodersPressCopyAndPasteAutomation | ported (`editor_basics_spec`): "LearnAndTheHorizontalEncodersPressCopyAndPasteAutomation" (#5459, with the main sync 2516a216c) |
| ShiftAndAGoldKnobsPressDeleteAutomation | ported (`editor_basics_spec`): "ShiftAndAGoldKnobsPressDeleteAutomation" (#5459, with the main sync 2516a216c) |
| TheHorizontalEncoderAndBackDeleteAutomation | ported (`editor_basics_spec`): "TheHorizontalEncoderAndBackDeleteAutomation" (#5459, with the main sync 2516a216c) |
| ShiftAndTheHorizontalEncoderChangeTheClipsLength | ported (`editor_basics_spec`): "ShiftAndTheHorizontalEncoderChangeTheClipsLength" (#5459, with the main sync 2516a216c) |
| ShiftAndTheHorizontalEncodersPressDoubleTheClip | ported (`editor_basics_spec`): "ShiftAndTheHorizontalEncodersPressDoubleTheClip" (#5459, with the main sync 2516a216c) |
| SelectAndShortcutPadsChooseTheParameter | ported (`editor_basics_spec`): "SelectAndShortcutPadsChooseTheParameter" (#5459, with the main sync 2516a216c) |
| AnOverviewPadOpensItsParameter | ported (`editor_basics_spec`): "AnOverviewPadOpensItsParameter" (#5459, with the main sync 2516a216c) |
| AGoldKnobTurnsAHeldRoutesStep | ported (`editor_basics_spec`): "AGoldKnobTurnsAHeldRoutesStep" (#5459, with the main sync 2516a216c) |
| AKitsEditorEditsItsRowOrTheKit | ported (`editor_basics_spec`): "AKitsEditorEditsItsRowOrTheKit" (#5459, with the main sync 2516a216c) |
| AMidiClipsCCRunsToOneHundredAndTwentySeven | ported (`editor_basics_spec`): "AMidiClipsCCRunsToOneHundredAndTwentySeven" (#5459, with the main sync 2516a216c) |
| TheArrangementsEditorEditsTheSongsParameters | ported (`editor_basics_spec`): "TheArrangementsEditorEditsTheSongsParameters" (#5459, with the main sync 2516a216c) |
| ShiftingInTheClipViewLeavesAutomation | ported (`clip_view_defaults_spec`): "ShiftingInTheClipViewLeavesAutomation" (#5459, with the main sync 2516a216c) |
| ClearingInTheClipViewLeavesAutomation | ported (`clip_view_defaults_spec`): "ClearingInTheClipViewLeavesAutomation" (#5459, with the main sync 2516a216c) |
| NudgingANoteLeavesAutomation | ported (`clip_view_defaults_spec`): "NudgingANoteLeavesAutomation" (#5459, with the main sync 2516a216c) |
| AutomationDrawnInTheViewSurvivesTheClipViewAndASave | ported (`save_reopen_spec`): "AutomationDrawnInTheViewSurvivesTheClipViewAndASave" (#5459, with the main sync 2516a216c) |
| ATwoPageClipsPagesAreDrawnAndShownApart | ported (`paging_undo_spec`): "ATwoPageClipsPagesAreDrawnAndShownApart" (#5459, with the main sync 2516a216c) |
| ZoomingOutShowsBothPagesOnOne | ported (`paging_undo_spec`): "ZoomingOutShowsBothPagesOnOne" (#5459, with the main sync 2516a216c) |
| PadSelectionsCursorStaysOnItsColumnThroughAScroll | ported (`paging_undo_spec`): "PadSelectionsCursorStaysOnItsColumnThroughAScroll" (#5459, with the main sync 2516a216c) |
| APageCopiedPastesOntoAnother | ported (`paging_undo_spec`): "APageCopiedPastesOntoAnother" (#5459, with the main sync 2516a216c) |
| PastingOnAPagePastTheClipsEndPastesNothing | ported (`automation_edits_spec`): "PastingOnAPagePastTheClipsEndPastesNothing"; the engine's guard: "the engine pastes nothing at or past the lane's end" |
| PastingInTheClipViewOnAPagePastTheClipsEndPastesNothing | ported (`note_clipboard_spec`): "PastingInTheClipViewOnAPagePastTheClipsEndPastesNothing" |
| EachEditIsUndoneAndRedone | ported (`paging_undo_spec`): "EachEditIsUndoneAndRedone" (#5459, with the main sync 2516a216c) |
| LengthChangesAreUndoneAndRedone | ported (`paging_undo_spec`): "LengthChangesAreUndoneAndRedone" (#5459, with the main sync 2516a216c) |
| PlaybackPlaysEachDrawnStep | ported (`playback_spec`): "PlaybackPlaysEachDrawnStep" (#5459, with the main sync 2516a216c) |
| StoppingPlaybackShowsTheClipValueAgain | ported (`automation_edits_spec`): "StoppingPlaybackShowsTheClipValueAgain", with the arrangement's, a held pad's and the clip view return's legs beside it |
| StartingPlaybackShowsTheValuePlaying | ported (`automation_edits_spec`): "StartingPlaybackShowsTheValuePlaying" |
| PlaybackPlaysALongPresssRampSmoothly | ported (`playback_spec`): "PlaybackPlaysALongPresssRampSmoothly" (#5459, with the main sync 2516a216c) |
| AGoldKnobTurnedWhileRecordingIsRecordedAndPlayedBack | ported (`playback_spec`): "AGoldKnobTurnedWhileRecordingIsRecordedAndPlayedBack" (#5459, with the main sync 2516a216c) |
| ASynthsFilterEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ASynthsFilterEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsFilterEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ASynthsFilterEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AMidiClipsCCEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "AMidiClipsCCEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| AMidiClipsCCEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "AMidiClipsCCEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsPitchBendEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ASynthsPitchBendEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsPitchBendEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ASynthsPitchBendEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsTimbreEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ASynthsTimbreEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsTimbreEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ASynthsTimbreEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsPressureEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ASynthsPressureEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsPressureEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ASynthsPressureEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AMidiClipsPitchBendEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "AMidiClipsPitchBendEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| AMidiClipsPitchBendEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "AMidiClipsPitchBendEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AMidiClipsTimbreEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "AMidiClipsTimbreEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| AMidiClipsTimbreEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "AMidiClipsTimbreEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AMidiClipsPressureEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "AMidiClipsPressureEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| AMidiClipsPressureEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "AMidiClipsPressureEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| ACvClipsPitchBendEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ACvClipsPitchBendEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ACvClipsPitchBendEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ACvClipsPitchBendEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| ACvClipsTimbreEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ACvClipsTimbreEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ACvClipsTimbreEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ACvClipsTimbreEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| ACvClipsPressureEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ACvClipsPressureEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ACvClipsPressureEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ACvClipsPressureEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsRouteEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ASynthsRouteEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsRouteEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ASynthsRouteEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AKitRowsRouteEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "AKitRowsRouteEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| AKitRowsRouteEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "AKitRowsRouteEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsDepthRouteEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "ASynthsDepthRouteEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| ASynthsDepthRouteEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "ASynthsDepthRouteEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AKitRowsDepthRouteEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "AKitRowsDepthRouteEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| AKitRowsDepthRouteEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "AKitRowsDepthRouteEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| TheSongsFilterEnteredAsTheArrangementPlaysWithInterpolation | ported (`entering_spec`): "TheSongsFilterEnteredAsTheArrangementPlaysWithInterpolation" (#5459, with the main sync 2516a216c) |
| TheSongsFilterEnteredAsTheArrangementPlaysWithoutInterpolation | ported (`entering_spec`): "TheSongsFilterEnteredAsTheArrangementPlaysWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AnAudioClipsFilterEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "AnAudioClipsFilterEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| AnAudioClipsFilterEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "AnAudioClipsFilterEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| AKitsFilterEnteredDuringPlaybackWithInterpolation | ported (`entering_spec`): "AKitsFilterEnteredDuringPlaybackWithInterpolation" (#5459, with the main sync 2516a216c) |
| AKitsFilterEnteredDuringPlaybackWithoutInterpolation | ported (`entering_spec`): "AKitsFilterEnteredDuringPlaybackWithoutInterpolation" (#5459, with the main sync 2516a216c) |
| UndoInPadSelectionModeShowsTheSelectedPadsValue | ported (`automation_edits_spec`) and (`paging_undo_spec`): "UndoInPadSelectionModeShowsTheSelectedPadsValue" (#5459, with the main sync 2516a216c) |
