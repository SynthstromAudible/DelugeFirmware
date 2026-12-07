# Parameter ownership tests

`ParameterTests` tests the production `ParamManager`, concrete parameter
collections, `AutoParam`, parameter vectors, containers, and sorter, built with
the rest of the firmware above its hardware (`../firmware/README.md`). It also
runs the existing lazy-vector tests using the same source as `SmallPointerTests`.
No manager or collection lifecycle algorithm is copied into the tests.

`StringTests` copies the firmware's `String` on the tests' allocator, which checks each
block it's asked the size of is one it gave out.

The manager tests cover:

- One shared main allocation, correct concrete-type alignment, and non-overlapping collections.
- Destruction of populated collections, including automation nodes and patch destination tables.
- Setup replacement, MIDI setup, and preservation of separately allocated expression parameters.
- Independent cloning, shallow-copy repair with `beenCloned`, and cloning without automation.
- Ownership transfer, existing destination collections, both expression-transfer policies, and self-transfer.
- Failures allocating the main block or expression block, preserving existing ownership and cleaning up partial work.

The patch cable reader tests (`patch_cable_read_tests.cpp`) read a sound's cables through the firmware's own JSON
reader, as a song or preset gives them:

- `CablesPastTheLimitAreNotedForTheLoadToShow`: a file with more cables than a sound holds loads those that fit, and
  notes what it dropped for the load to show once it's finished, rather than showing it as it's read, which a loading
  animation after the read would hide.
- `CablesWithinTheLimitNoteNothingDropped`: a file within the limit loads every cable and notes nothing dropped.

The firmware's own allocator isn't built: `mocks/memory.cpp` stands in for it.
It tracks live blocks and frees, rejects interior/duplicate frees, and supports
allocation-failure injection. A CppUTest plugin checks after **every** test,
including the shared lazy-vector tests, that the firmware holds no more
allocations than when the test began (`../firmware/leak_checks.h`): its global
objects keep allocations of their own. A call reaching the hardware below the
firmware fails the test instead of silently succeeding.

The allocator deliberately declines in-place growth and shrinking; these tests
do not validate firmware allocator size classes, voice stealing, or playback/UI
behavior. They also do not provide comprehensive AutoParam value/serialization coverage.

The dropped cable tests (`dropped_cable_read_tests.cpp`) read a sound's cables past the limit through the firmware's
own JSON reader:

- `ACablePastTheLimitIsDroppedUnread`: a cable read once every slot is used is dropped without reading its
  automation, so reading it costs no memory, however long its automation.
- `ADepthCableWithoutRoomIsDroppedUnread`: a cable controlling a route's depth without a slot for itself and the
  route is dropped the same way, and the route still loads.

## Running

The firmware's sources need 32-bit pointers, so the tests are built only where the tests build 32-bit: on Linux, as
in CI (`tests/CMakeLists.txt` adds `-m32` there). On macOS, build them in a Linux machine or container with the
multilib toolchain.

```sh
cmake -S tests -B build/tests -G Ninja
cmake --build build/tests --target ParameterTests
ctest --test-dir build/tests -R '^ParameterTests$' --output-on-failure
```

Run a specific group directly with `build/tests/unit/parameters/ParameterTests -g ParamManagerTests -v`.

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
