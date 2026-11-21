# Parameter unit tests

These tests check the parameter code against the production sources in `src/deluge`, not copies of them. There are
172 parameter tests, in the binaries described below.

They cover how a parameter's value is built from its layers (an output's baseline, a clip's offset from it, and
automation relative to the clip value), how those layers are stored, edited, saved, loaded and rendered, and
along with the bugs found while building them.

## At a glance

| File | Binary | Test groups | Covers |
| --- | --- | --- | --- |
| `param_manager_tests.cpp` | `ParameterTests` | `ParamManagerTests` | Allocation, cloning, ownership transfer and destruction of a manager's collections |
| `string_tests.cpp` | `ParameterTests` | `StringTests` | The firmware's `String`, whose copies share their memory |
| `patch_cable_read_tests.cpp` | `ParameterTests` | `PatchCableReadTests` | Reading a sound's patch cables, and noting those it drops for the load to show |
| `dropped_cable_read_tests.cpp` | `ParameterTests` | `DroppedCableReadTests` | Dropping the patch cables a full sound can't hold without reading them |
| `auto_param_tests.cpp` | `ParameterTests` | `AutoParamTests`, `BoundParamDataTests` | Automation curves, their storage, undo, evaluation and file strings |
| `../parameter_value_tests.cpp` | `UnitTests` | `ParameterValueTests`, `AutomationValueTests` | The value classes' layered arithmetic |
| `parameter_control_value_tests.cpp` | `ParameterTests` | `ParameterControlValueTests` | Which layer a control reads and edits |
| `parameter_io_tests.cpp` | `ParameterTests` | `ParameterIOTests` | The JSON and XML parameter readers |
| `parameter_save_tests.cpp` | `ParameterTests` | `ParameterSaveTests` | Writing parameters to files, and loading them back |
| `midi_param_tests.cpp` | `ParameterTests` | `MIDIParamVectorTests` | MIDI CC storage |
| `param_render_values_tests.cpp` | `ParameterTests` | `ParamRenderValuesTests` | The resolved values rendering reads |
| `tests/32bit_unit_tests/container/` lazy-vector cases | `ParameterTests` | as in `SmallPointerTests` | Curve ownership and the clip-binding tag, from the same source as `SmallPointerTests` |

## How the tests guard against regressions

- **The firmware itself.** `ParameterTests` is built on everything the firmware runs above its hardware
  (`../firmware`), as `InstrumentTests` is: the parameter code, the instruments, clips, song, playback, action logger
  and UI. Only what's below the hardware stands in (`../firmware/unbuilt.h`). No parameter, manager or collection
  algorithm is copied into the tests, so a test can't pass against a copy that has drifted from the firmware.
- **A test for each bug found.** Most tests past the basic value model were written for a bug found in review or
  testing. Each was checked to fail with its fix removed, so it would catch the bug coming back. The categories
  below say which kinds of bug each group guards against.
- **Every allocation can fail.** The host allocator can fail a chosen allocation (`failAllocationAfter()`). Tests
  which loop over every allocation point check that an operation which runs out of memory either completes or
  changes nothing, and reports the failure.
- **No leaks, no double frees.** The allocator tracks live blocks, and rejects interior and duplicate frees. The
  runner checks after **every** test that it left no firmware allocation behind (`../firmware/leak_checks.h`).
- **No silent services.** Below the hardware, a question is answered as with nothing connected, and anything else
  fails the test which reaches it, naming the function (`../firmware/unbuilt.h`).

### Bugs these tests were written for

These are the kinds of bug found in review or testing which the tests now guard against. Each test was checked to
fail with its fix removed.

| Bug | How it showed | Tests |
| --- | --- | --- |
| Routes created with a different polarity in each clip | Switching clips changed how a source modulated its destination | `ASongSavesARoutesPolarityWithItsStrength` |
| A parameter changing while the file was written | A saved value mixing two states, a CC written twice, or a polarity paired with another cable's strength | `LayeredStringIsWrittenFromOneCopyWhileTheParameterChanges`<br>`MidiCurveEditedDuringSaveIsWrittenFromOneCopy`<br>`MidiCCAddedDuringSaveIsCreatedAndEachCCIsWrittenOnce`<br>`ExpressionAutomationStartedDuringSaveIsWrittenFromOneCopy`<br>`PresetSaveRetainsSerializedValueWhileAutomationAdvances` |
| A load losing data without saying so | A curve shortened, or baselines missing, after loading without memory | `ACurveWithoutMemoryForItsNodesFailsTheLoad`<br>`LayeredStringReportsNodesItCouldNotHold` |
| The JSON reader losing the fields after one it didn't know | Parameters after an unknown field, string, literal, decimal number or object value didn't load | `UnknownJsonFieldsAreSkippedWithoutLosingNextParameter`<br>`UnknownJsonValuesIgnoreBracesAndQuotesInStrings`<br>`UnknownJsonLiteralsDoNotConsumeFollowingParameters`<br>`UnknownJsonNumbersDoNotConsumeFollowingParameters`<br>`EmptyJsonParameterTableDoesNotConsumeNextValue`<br>`ANestedJsonParameterValueIsSkippedWhole`<br>`ANestedJsonNamedParameterValueIsSkippedWhole` |
| The JSON reader reading a value of another type | A known parameter's string, boolean or null value, or a number with a fraction or exponent, left the reader inside it, losing the parameters and fields after it | `AJsonParameterValueOfAnotherTypeIsSkippedWhole`<br>`ASongsJsonBaselineOfAnotherTypeIsSkippedWhole`<br>`ASongsJsonRouteBaselineOfAnotherTypeIsSkippedWhole`<br>`ALayeredJsonParameterOfAnotherTypeIsSkippedWhole` |
| A song string or CC read wrongly | Lower-case hex loaded as another value, an unreadable CC string changed the CC, or an older song's CC wasn't sent on the first play | `LayeredStringsReadHexDigitsInEitherCase` |
| A value past a parameter's range clamped by an edit | A hidden overshoot lost, so the value came back wrong after moving into range | `ClipEditRetainsUnclampedCurveOvershoot`<br>`UndoPreservesScalarOvershootAfterLinkedBaselineChange`<br>`RebindingSamePresetPreservesClippedOvershoot` |
| A loaded curve keeping room it doesn't use | A curve of wide offsets kept half as much memory again as its nodes, and one read up to a limit the room of every node in the file | `LayeredStringOfWideOffsetsKeepsOnlyItsNodes`<br>`LayeredStringCutShortKeepsOnlyTheNodesItRead` |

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

### Manager ownership

**Intent.** A `ParamManager` owns its collections in one shared allocation, with expression parameters allocated
separately. These tests check setup, cloning, ownership transfer ("stealing") and destruction.

**Detects.** Collections which overlap or are misaligned in the shared block; leaks or double frees of collections,
automation nodes and patch destination tables; a clone sharing nodes with its source; a shallow copy not repaired by
`beenCloned()`; expression parameters lost or duplicated by a transfer; and a failed allocation leaving the manager
half set up.

**Guards against.** Crashes and memory corruption when clips are duplicated, deleted or have their instrument
changed, and leaks under memory pressure.

| Test | Group | What it checks |
| --- | --- | --- |
| `PatchedSetupUsesOneAlignedAllocation` | ParamManagerTests | Patched setup uses one aligned allocation. |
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
| `AStandaloneUnpatchedSetsCloneHasItsOwnResolvedValues` | ParamManagerTests | Alone, an unpatched set's resolved render values take a block of their own, keeping the set in the allocator's 1 KB class. A clone gets its own block, before anything else, so failing to get it allocates nothing. |
| `ASoundsUnpatchedSetKeepsItsResolvedValuesInTheSharedBlock` | ParamManagerTests | With patched parameters and cables, the unpatched set's resolved values follow it in their shared block. |
| `ExpressionAllocationFailureLeavesMainCollectionsIntact` | ParamManagerTests | Expression allocation failure leaves main collections intact. |
| `CloneAllocationFailuresPreserveSourceAndDestination` | ParamManagerTests | Clone allocation failures preserve source and destination. |
| `BeenClonedRepairsShallowCopyWithoutFreeingOriginal` | ParamManagerTests | Been cloned repairs shallow copy without freeing original. |
| `FailedBeenClonedClearsBorrowedPointers` | ParamManagerTests | Failed been cloned clears borrowed pointers. |
| `MIDISetupReplacesPatchedBlockAndPreservesExpression` | ParamManagerTests | MIDI setup replaces patched block and preserves expression. |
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
the automation while recording, and a region when one is selected. These tests call the production
control-value reader and scalar-edit operation.

**Detects.** Reads which need an AutoParam, or allocate a curve or a MIDI CC, just to read a value; an edit of the
clip value which disturbs the curve or the live interpolation state, or loses an overshoot; a patch cable behaving
differently from a fixed parameter.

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
| `PresetSaveRetainsSerializedValueWhileAutomationAdvances` | AutoParamTests | Preset save retains serialized value while automation advances. |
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

### Patch cable reading

**Intent.** A sound's file can hold more patch cables than a sound does. The reader loads those that fit, drops the
rest without reading them, and notes what it dropped for the load to show once it's finished.

**Detects.** A warning shown as the cables are read, which a loading animation after the read hides; a dropped
cable's automation read into memory before it's thrown away.

| Test | Group | What it checks |
| --- | --- | --- |
| `CablesPastTheLimitAreNotedForTheLoadToShow` | PatchCableReadTests | A sound whose file has more cables than a sound holds loads those that fit. What it drops is noted for the load to show once it's finished, not shown as it's read: a loading animation after the read would hide it. |
| `CablesWithinTheLimitNoteNothingDropped` | PatchCableReadTests | A file within the limit loads every cable, and shows and notes nothing dropped. |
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
- AutoParam privately owns the AutoParamData implementation. Standalone data fixtures prepare interpolation and
  undo inputs without mutable access to a live AutoParam's storage. There's no test-only friend, alternate
  implementation or access-check script.
- C++ compile-time assertions check that the internal value and curve helpers, mutable-base conversion and mutable
  node storage are inaccessible to ordinary callers.
- The production JSON writer writes into memory instead of a file, and the production JSON reader reads it back.

### What isn't covered

- Firmware allocator size classes, voice stealing, and playback or UI behaviour.
- Physical encoder input, whole UI transactions and menu commands. Changing a `ClipParamValue` directly tests that
  value object, not its callers.
- Whole-song loading and physical SD IO: there's no card, so the readers and writers are tested on their own.
- Whole-song save, reset and stop routing through the UIs, which is checked in the emulator (delugemu).
- Song loading's JSON reading of `midiParams`, which doesn't enter the JSON objects, and predates this format.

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
