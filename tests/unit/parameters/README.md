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
- `auto_param_tests.cpp` tests actual AutoParamData node operations, attribute
  serialization/deserialization, cloning, automation deletion/recreation, undo/redo state
  capture and exchange (including saturated clip adjustments) and live
  interpolation-context preservation and undoable-trim replacement preparation.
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

`parameter_control_tests.cpp` tests the production layer-selection policies, including live expression controls. Value tests cover full-width detachment and rebinding.

These cases do not simulate physical encoder input, whole UI transactions or menu reset
commands. Changing a ClipParamValue directly tests that value object's behavior,
not those callers. Parser and attribute IO tests do not exercise whole-song loading or physical SD IO.

The trim regression cases call the production replacement-vector preparation used
by `AutoParam::trimToLength()`, then exercise real vector ownership and undo/redo
state exchange. They do not instantiate the UI action logger or a clip-length UI.

Relative-value persistence tests retain positive and negative overshoot, truncated timelines, wide scalars and clones using the production serializer and reader.

Preset-save tests exercise the production scoped snapshot and scalar rebasing helper, preserving hidden overshoot and relative curves. The snapshot retains actual serialized values while automation advances; song serialization does not change the baseline. Whole UI save transactions require emulator validation.

`parameter_control_value_tests.cpp` compiles the production control-value reader
and scalar-edit operation. It checks scalar reads without AutoParam, preservation
of curve storage and interpolation state, and saturation. Compile-time assertions
verify that live setters and internal representation helpers are not public.

Access checks and explicit-editor tests use live AutoParam through its production interface.
Standalone data fixtures use the same production value and storage implementations.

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
