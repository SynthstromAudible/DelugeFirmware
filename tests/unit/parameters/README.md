# Parameter unit tests

`ParameterTests` compiles the production `ParamManager`, concrete parameter
collections, `AutoParam`, parameter vectors, value and control-value classes,
deserializers, containers, and sorter from `src/deluge`, and runs them with the
same CppUTest `TEST_GROUP` / `TEST` fixtures and assertions as the existing unit
tests. No parameter, manager or collection algorithm is copied into the tests.

- `../parameter_value_tests.cpp` runs in the existing `UnitTests` binary. It tests
  the production value classes, offset widths, rebinding, saturation and interpolation.
- `param_manager_tests.cpp` covers manager ownership: one shared main allocation with
  correct concrete-type alignment and non-overlapping collections; destruction of populated
  collections, including automation nodes and patch destination tables; setup replacement,
  MIDI setup and preservation of separately allocated expression parameters; independent
  cloning, shallow-copy repair with `beenCloned` and cloning without automation; ownership
  transfer, existing destination collections, both expression-transfer policies and
  self-transfer; and failures allocating the main block or expression block, preserving
  existing ownership and cleaning up partial work.
- `auto_param_tests.cpp` and `midi_param_tests.cpp` test the production AutoParamData
  node operations, attribute serialization/deserialization, cloning, automation
  deletion/recreation, undo/redo state capture and exchange (including saturated clip
  adjustments) and live interpolation-context preservation, undoable-trim replacement
  preparation, and MIDI parameter insertion/deletion, binding, and detachment before an
  output is destroyed.
- `param_render_values_tests.cpp` runs the production render-value cache over AutoParamData: first
  reads, reuse until a value changes, clip-value and baseline edits after the values are resolved,
  automated reads, playback updates which skip a refresh, and a clone resolving from its own layers.
  Every read goes through `ParamRenderValues`, so a stale resolved array fails.
- `parameter_io_tests.cpp` compiles the production JSON/XML deserializers and shared
  parameter-table reader. It checks full-width IDs, empty tables, unknown fields,
  and preservation of subsequent fields. Only the file byte transport is mocked.
- The lazy-vector cases from `tests/32bit_unit_tests/container/` also run in
  `ParameterTests`, using the same source as `SmallPointerTests`. They cover curve
  ownership and preservation of the clip-binding tag.

Host adapters replace memory allocation, file bytes and external playback/UI services.
The allocator tracks live blocks and frees, rejects interior/duplicate frees,
and supports allocation-failure injection. The target's own runner installs a CppUTest
plugin which checks for leaked firmware allocations after **every** test.
Unexpected playback/UI calls fail instead of silently succeeding.

The host defines `AudioEngine::bypassCulling` because the real `ResizeableArray`
writes it under allocation pressure; its firmware definition lives in
`voice_culling.cpp`, beside the audio engine, which is not linked into this test target.
This is storage for an external dependency, not a replacement for the container logic.

Unrelated firmware entry points are discarded by the linker, while virtual
collection methods remain linked. The mocks supply their external dependencies.
The allocator deliberately declines in-place growth and shrinking; these tests
do not validate firmware allocator size classes, voice stealing, or playback/UI
behavior.

`parameter_control_tests.cpp` tests the production layer-selection, automation
transition, and undo-action policies used by the firmware callers. It covers
expression/live input, linked controls and feedback, recording/region exceptions,
inactive MIDI automation removal, tempo-clock refresh selection, and linked
sound-menu undo eligibility. Value tests exercise full-width detachment/rebinding
and MIDI backup destruction with the real storage classes. AutoParam tests cover
effective-tempo edits with positive and negative automation offsets.

These cases do not simulate physical encoder input, whole UI transactions or menu reset
commands. Changing a ClipParamValue directly tests that value object's behavior,
not those callers. Parser and attribute IO tests do not exercise whole-song loading or physical SD IO.

The trim regression cases call the production replacement-vector preparation used
by `AutoParam::trimToLength()`, then exercise real vector ownership and undo/redo
state exchange. They do not instantiate the UI action logger or a clip-length UI.

The save/reload regression cases exercise the production supplemental relative
serializer and reader with positive and negative overshoot, retained timeline
limits, and saturated cloning. Preset rebasing tests preserve another clip's
hidden overshoot and leave unrelated owners untouched. Tempo tests exercise the
clock-value boundary and the production undo transaction, including coalesced
edits and redo with a relative curve. Whole-song UI save/reset/stop routing is
validated separately in delugemu; these unit tests do not emulate those UIs.

Preset-save tests also verify that the scoped snapshot retains the actual
serialized value while automation advances and does not alter the baseline
itself. Bound-data tests round-trip relative data through the production cloning
algorithm with independently bound scalars. MIDI tests exercise real entry/vector
loading and relocation, and the control tests also check a real PatchCable.

`parameter_control_value_tests.cpp` compiles the production control-value reader
and scalar-edit operation. It verifies distinct preset/clip/live reads, scalar
reads with no AutoParam, unchanged curve storage and interpolation state after
editing, saturation, and patch-cable behavior. MIDI tests call the production
sparse-vector control reader, including absent CCs without materialization.
The tempo setup regression preserves the saved scalar and nodes while reconciling
the live value from the timer. These tests don't mock ParamCollection; the action logger, playback and UI are only
fail-on-call stubs, so full dispatcher/caller behavior is exercised separately in delugemu.

C++ compile-time assertions verify that the live setter and internal scalar/curve
helpers are inaccessible to ordinary callers. These checks supplement the
production-code value tests.

AutoParam privately owns the AutoParamData implementation. Standalone data fixtures
can prepare interpolation/undo inputs without obtaining privileged access to a
live AutoParam. The production setup, ownership, playback and live-input interface
constructors are inaccessible to tests and ordinary callers. Compile-time checks
cover those constructors, private setters, mutable-base conversion and node access.
There is no test-only friend, alternate implementation, or access-check script.

## Running

Use a compiler supporting C++23 and the repository's normal host test setup:

```sh
cmake -S tests -B build/tests -G Ninja
cmake --build build/tests --target UnitTests ParameterTests
ctest --test-dir build/tests -R '^(UnitTests|ParameterTests)$' --output-on-failure
```

Run a specific group directly with the standard CppUTest arguments, for example
`build/tests/unit/parameters/ParameterTests -g AutoParamTests -v` or
`build/tests/unit/UnitTests -g ParameterValueTests -v`. The x86 PR workflow builds
and runs both binaries through CTest.

For AddressSanitizer and UndefinedBehaviorSanitizer, use a separate build directory:

```sh
cmake -S tests -B build/parameter-sanitizers -G Ninja \
  -DCMAKE_C_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build build/parameter-sanitizers --target ParameterTests
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build/parameter-sanitizers -R '^ParameterTests$' --output-on-failure
```

The top-level test configuration selects 32-bit builds on Linux and native builds
on macOS; Linux therefore also needs the usual multilib toolchain and sanitizer libraries.
