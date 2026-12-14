# Fuzzing the firmware with libFuzzer

The gesture tests ([GESTURE_TESTS.md](GESTURE_TESTS.md)) make random choices from a seed: which gesture, and with what
arguments. Each seed is a blind guess, so they rarely reach code that needs a long, particular run of gestures. The
fuzzers here hand those same choices to [libFuzzer](https://llvm.org/docs/LibFuzzer.html), which is coverage guided.

libFuzzer runs each input and measures which edges between the firmware's basic blocks it reaches, and which values
the firmware compares. It keeps any input that reaches an edge no earlier input reached, and builds new inputs by
mutating the ones it kept. So it works its way along paths, not just to code. Every path it finds stays in its corpus,
and the next run starts from there.

Anything that fails a gesture test also fails a fuzzer input, and libFuzzer saves the input:

- a check made after each gesture
- a freeze (`FREEZE_WITH_ERROR()`)
- a crash
- reaching firmware the tests don't build

## The fuzzers

Both are built from the firmware above its hardware (`../firmware`), as the instrument tests are. Only the firmware's
own code is instrumented for coverage.

| Fuzzer | Input | What it reaches |
| --- | --- | --- |
| `GestureFuzzer` (`gesture_fuzzer.cpp`) | The gesture tests' choices: scenario, setup, each gesture and its arguments | Everything the gestures reach, through the UI, as a user would |
| `ModelStackFuzzer` (`model_stack_fuzzer.cpp`) | A parameter, the clip's length and zoom, then AutoParam edits through its model stack | The automation's node code, about ten times faster, without the UI drawing in between |

Each byte of an input is one choice, or two bytes where there are more than 256 options, so libFuzzer's mutations
change, add or remove one choice at a time. An input ends when its bytes run out.

**`GestureFuzzer`** runs one gesture sequence per input. It uses the same scenarios, gestures and checks as the
gesture tests (`gestures::runSequence()`), so whatever is added there is fuzzed too.

**`ModelStackFuzzer`** works one level down. It gets the parameter's model stack the way the automation editor does,
then calls `AutoParam` directly. Each call is one a view or note row makes, with arguments in the range that caller
gives:

- a pad's region, or a ramp's
- a shift
- a page's copy and paste
- a delete
- an undo or a redo
- an MPE expression's region delete

After each call, it checks that the nodes run strictly up the loop. Arguments in range don't make every state
reachable, though. **Before reporting what it finds, reach it with gestures.** Calls that go beyond what the
firmware's callers do turn up false findings. Two found while it was written:

- A copy that didn't free the last copy first led to E453.
- A region delete on a route crashed; the firmware only deletes regions of MPE expressions.

## Building

The fuzzers need clang, libFuzzer and a 32-bit build, as the firmware's sources need 32-bit pointers. They're built
only with `-DDELUGE_FUZZ=ON`.

On amd64 Linux, whose clang has a 32-bit libFuzzer (`libclang_rt.fuzzer-i386.a`):

```sh
sudo apt-get install -y clang lld ninja-build gcc-multilib g++-multilib
CC=clang CXX=clang++ cmake -B build-fuzz -S tests -G Ninja -DDELUGE_FUZZ=ON -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld
cmake --build build-fuzz --target GestureFuzzer ModelStackFuzzer
```

Where clang has no 32-bit libFuzzer, e.g. an arm64 Linux VM on an Apple Silicon Mac running i386 binaries under
qemu-user, `build_libfuzzer.sh` builds one from LLVM's source. Give it to CMake:

```sh
tests/unit/instruments/build_libfuzzer.sh ~/fuzz          # ~/fuzz/libFuzzer-i686.a
CC=clang-19 CXX=clang++-19 cmake -B build-fuzz -S tests -G Ninja -DDELUGE_FUZZ=ON \
  -DCMAKE_C_COMPILER_TARGET=i686-linux-gnu -DCMAKE_CXX_COMPILER_TARGET=i686-linux-gnu \
  -DDELUGE_FUZZ_RUNTIME=$HOME/fuzz/libFuzzer-i686.a -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld-19
export QEMU_LD_PREFIX=/usr/i686-linux-gnu
```

Link with lld. GNU ld keeps every function the coverage tables point at, so it pulls in drivers the tests don't build,
and the link fails.

The firmware is built with gcc, so a few things are set for clang:

- `-msse2`, for SIMDe's half floats.
- A higher constexpr step limit, for `validateParams()`.
- The tests' own `arm_neon_shim.h` (`../firmware/host`).
- `-ftrivial-auto-var-init=zero` in the fuzz build, so that locals start at zero (see "Clang isn't the firmware's
  compiler").

The fuzz build is a release build (`NDEBUG`) with the development checks on, as a test build for the device is. So it
stops where such a build freezes, but not on the debug build's node order checks (E117, E378, E433), which the device
doesn't make. Configure with `-DDELUGE_FUZZ_DEBUG_CHECKS=ON` to fuzz with them.

## Running

```sh
mkdir -p corpus crashes
build-fuzz/unit/instruments/GestureFuzzer corpus -artifact_prefix=crashes/ -max_len=400 -timeout=30
```

To fuzz in parallel, and carry on past what it finds, run with `-fork=N -ignore_crashes=1`. Each crashing input is
saved to `crashes/`. Keep `corpus/` between runs: libFuzzer starts again from every path it found before.

In a single process, libFuzzer prints a line each time an input reaches something new. `cov` is the edges reached so
far, and `ft` is the features (edges counted by how often they're hit, and the values compared). With `-fork`, the
first process prints the merged totals.

## When it finds something

What the runs so far found, and what's still open, is in [GESTURE_TESTS.md](GESTURE_TESTS.md)'s "Findings" and
"Status".

libFuzzer prints what failed, then saves the input as `crashes/crash-<sha1>`. To turn it into a gesture file, run the
input again with `DELUGE_GESTURES_DUMP` set:

```sh
DELUGE_GESTURES_DUMP=repro.txt build-fuzz/unit/instruments/GestureFuzzer crashes/crash-<sha1>
tests/unit/instruments/gestures.py shrink repro.txt > shrunk.txt   # with the gcc build's InstrumentTests
tests/unit/instruments/gestures.py replay shrunk.txt
```

For `ModelStackFuzzer`, run the input with `DELUGE_FUZZ_TRACE=1` to print the parameter and each edit.

For a backtrace, run the fuzzer on the input under gdb, with a breakpoint on `freezeWithError` for a freeze. Under
qemu-user, that's `qemu-i386 -g PORT` and `gdb-multiarch`.

### Clang isn't the firmware's compiler

The device's firmware is built with gcc, and so are the gesture tests, but the fuzzers need clang. Where the firmware's
behaviour is undefined, the two compilers can do different things.

The first input the fuzzer found shows how. `InstrumentClip::getNoteRowOnScreen()` leaves `noteRowId` unset for an
empty row and passes it on. Clang used that to drop the null check in front of `getNoteRowId()`, which then froze
with E380. The gcc build passes the same sequence.

The fuzz build sets `-ftrivial-auto-var-init=zero` so that the fuzzers find what the device can do, not what clang
makes of undefined behaviour. So before reporting a finding, replay its gesture file with the gcc build.

## Coverage

`fuzz_coverage.py` says how much of the firmware a corpus reaches, and where it doesn't, which is where a new gesture,
scenario or fuzzer would find most:

```sh
tests/unit/instruments/fuzz_coverage.py build-fuzz/unit/instruments/GestureFuzzer corpus \
    --symbolizer llvm-symbolizer-19 --depth 3
tests/unit/instruments/fuzz_coverage.py build-fuzz/unit/instruments/GestureFuzzer corpus \
    --symbolizer llvm-symbolizer-19 --uncovered src/deluge/gui/menu_item
```

It runs the fuzzer once over the corpus with `-print_coverage=1` and prints, for each directory of `src/deluge`, the
functions reached of those built and the edges reached in them; `--uncovered DIR` lists that directory's functions no
input reached, most edges first, and `--json OUT` writes every function's counts, to compare two runs. Under
qemu-user, pass the emulator with `--runner`. libFuzzer describes an address only through a sanitizer's runtime,
which the fuzzers don't have: `fuzz_symbolizer.cpp` describes each address as itself, less where the fuzzer is
loaded, and the script looks it up in the fuzzer's debug information.

Edges in code the host doesn't run (the audio engine and the voices, which render nothing without a codec; the SD
card's files) stay at zero whatever the corpus.
