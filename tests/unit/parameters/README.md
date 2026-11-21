# Parameter unit tests

These tests check the parameter code against the production sources in `src/deluge`, not copies of them. There are
55 parameter tests, in the binaries described below.

They cover how a parameter manager owns its collections, and the AutoParam storage the layered values are built on.

## At a glance

| File | Binary | Test groups | Covers |
| --- | --- | --- | --- |
| `param_manager_tests.cpp` | `ParameterTests` | `ParamManagerTests` | Allocation, cloning, ownership transfer and destruction of a manager's collections |
| `string_tests.cpp` | `ParameterTests` | `StringTests` | The firmware's `String`, whose copies share their memory |
| `patch_cable_read_tests.cpp` | `ParameterTests` | `PatchCableReadTests` | Reading a sound's patch cables, and noting those it drops for the load to show |
| `dropped_cable_read_tests.cpp` | `ParameterTests` | `DroppedCableReadTests` | Dropping the patch cables a full sound can't hold without reading them |
| `auto_param_tests.cpp` | `ParameterTests` | `AutoParamTests` | Automation curves, their storage, undo, evaluation and file strings |
| `../parameter_value_tests.cpp` | `UnitTests` | `ParameterValueTests`, `AutomationValueTests` | The value classes' layered arithmetic |
| `tests/32bit_unit_tests/container/` lazy-vector cases | `ParameterTests` | as in `SmallPointerTests` | Curve ownership and the clip-binding tag, from the same source as `SmallPointerTests` |

## How the tests guard against regressions

- **The firmware itself.** `ParameterTests` is built on everything the firmware runs above its hardware
  (`../firmware`), as `InstrumentTests` is: the parameter code, the instruments, clips, song, playback, action logger
  and UI. Only what's below the hardware stands in (`../firmware/unbuilt.h`). No parameter, manager or collection
  algorithm is copied into the tests, so a test can't pass against a copy that has drifted from the firmware.
- **Every allocation can fail.** The host allocator can fail a chosen allocation (`failAllocationAfter()`). Tests
  which loop over every allocation point check that an operation which runs out of memory either completes or
  changes nothing, and reports the failure.
- **No leaks, no double frees.** The allocator tracks live blocks, and rejects interior and duplicate frees. The
  runner checks after **every** test that it left no firmware allocation behind (`../firmware/leak_checks.h`).
- **No silent services.** Below the hardware, a question is answered as with nothing connected, and anything else
  fails the test which reaches it, naming the function (`../firmware/unbuilt.h`).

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
| `ZeroOffsetFollowsSuppliedBase` | AutomationValueTests | Zero offset follows supplied base. |
| `CachedValueTracksBaseAndOffsetChanges` | AutomationValueTests | Cached value tracks base and offset changes. |
| `FullWidthDifferencesAreRetained` | AutomationValueTests | Full width differences are retained. |
| `OvershootSurvivesClamping` | AutomationValueTests | Overshoot survives clamping. |
| `CopiedCacheUsesItsOwnBaseAndOffset` | AutomationValueTests | Copied cache uses its own base and offset. |
| `InterpolationPrecedesClamping` | AutomationValueTests | Interpolation precedes clamping. |
| `RebindingPreservesSaturatedClipAdjustment` | ParameterValueTests | Rebinding preserves saturated clip adjustment. |
| `DetachingFullWidthAdjustmentRetainsBothSigns` | ParameterValueTests | Detaching full width adjustment retains both signs. |
| `RebindingToOppositeExtremePreservesUnclampedValue` | ParameterValueTests | Rebinding to opposite extreme preserves unclamped value. |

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
| `ExpressionAllocationFailureLeavesMainCollectionsIntact` | ParamManagerTests | Expression allocation failure leaves main collections intact. |
| `CloneAllocationFailuresPreserveSourceAndDestination` | ParamManagerTests | Clone allocation failures preserve source and destination. |
| `BeenClonedRepairsShallowCopyWithoutFreeingOriginal` | ParamManagerTests | Been cloned repairs shallow copy without freeing original. |
| `FailedBeenClonedClearsBorrowedPointers` | ParamManagerTests | Failed been cloned clears borrowed pointers. |
| `MIDISetupReplacesPatchedBlockAndPreservesExpression` | ParamManagerTests | MIDI setup replaces patched block and preserves expression. |
| `EmptyAndExpressionOnlyManagersCanBeCloned` | ParamManagerTests | Empty and expression only managers can be cloned. |
| `CloneWithoutAutomationKeepsValuesButDoesNotShareNodes` | ParamManagerTests | Clone without automation keeps values but does not share nodes. |
| `ProductionSorterKeepsRecordsTogether` | ParamManagerTests | The collection source links QuickSorter. Exercise its host pointer arithmetic with records so the test also checks that sorting preserves payloads. |

### Automation curves

**Intent.** Automation nodes, their interpolation, and reading and writing them, through the production
AutoParam operations.

**Detects.** Interpolation between nodes picking the wrong value, and nodes read or written wrongly.

**Guards against.** Automation that plays differently after an edit, a copy or a reload.

| Test | Group | What it checks |
| --- | --- | --- |
| `InterpolatesNodes` | AutoParamTests | Interpolates nodes. |

### File strings

**Intent.** Reading and writing a parameter's value and nodes as file attributes.

**Detects.** Values or nodes that don't survive being written and read back.

**Guards against.** Songs that load differently from how they were saved.

| Test | Group | What it checks |
| --- | --- | --- |
| `WritesCurrentValueAndNodes` | AutoParamTests | Writes current value and nodes. |
| `ReadsCurrentValueAndNodes` | AutoParamTests | Reads current value and nodes. |
| `ReadsLegacyScalar` | AutoParamTests | Reads legacy scalar. |

### Access boundaries

**Intent.** AutoParam's node vector and playback state change only through its own operations.

**Detects.** A live parameter edited through its data view rather than its own interface.

| Test | Group | What it checks |
| --- | --- | --- |
| `EditingInterfaceUpdatesTheLiveParameterWithReadOnlyInspection` | AutoParamTests | Editing interface updates the live parameter with read only inspection. |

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

### What isn't covered

- Firmware allocator size classes, voice stealing, and playback or UI behaviour.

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
