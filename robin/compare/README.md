# Robin's build beside CMake's

These scripts compare what [Robin](../../docs/dev/robin.md) builds in this checkout with what CMake builds in it. They
go together with CMake's files: once those are gone, so can this folder.

| Script | What it builds and compares | CMake's build |
|---|---|---|
| `check_firmware.py` | [The firmware](#the-firmware): flags, options, images | `build` |
| `check_specs.py` | The unit specs: flags, and what each says when it runs | `build/test-host` |
| `check_specs.py --arm` | The same for the device's processor | `build/test-arm` |
| `check_app.py` | The app for a computer: flags. Runs the gates of `./dbt test` with Robin's simulator | `build/host-app` |
| `check_clap.py` | The plugins, which it loads: flags | Where `--cmake` says |
| `check_sanitized.py` | [The specs with sanitizers](#with-sanitizers), which CMake has in part | |
| `check_screens.py` | Nothing: it runs [two images in the emulator](#the-firmware-in-an-emulator) | |

`--cmake` names another build, which has to be of this checkout and made with the same compiler. To compare sources,
flags and generated files, it only has to be configured. `check_specs.py` also needs it built, unless there is
`--flags-only`, or `--no-run`, which runs no test either. `check_firmware.py` compiles what it needs in it. `--jobs`
says how much runs at once, and the scripts keep their files in `.robin/compare`.

CI runs `check_firmware.py --parts flags` and `check_specs.py --no-run` for each pull request and each push to `next`. The
rest runs by hand.

The gates only run a simulator where `./dbt test` builds its own. So `check_app.py` puts Robin's there, and removes it
at the end: `./dbt test --prebuilt` needs CMake's built again afterwards.

`check_app.py --build` takes another build of the app:

| Build | What the script does with it | CMake's build |
|---|---|---|
| `host-app` | Runs the gates of every pull request | `build/host-app` |
| `host-app-arm` | Runs its gates in an emulator | `build/host-app-arm` |
| `host-app-asan` | Runs its gates. `app-asan-preset-load` and `app-asan-ui-scenes-spec` fail, with CMake's build too | `build/host-app-asan` |
| `host-app-cov` | Runs one scenario and reads what it reached | `build/coverage/host-app` |
| `host-app-tsan` | Only builds it: linking it needs a Rust standard library built the same way | `build-embassy-hostapp-tsan` |

CMake's build of the plugins, of `tools/clap`, needs
`-DCMAKE_CXX_STDLIB_MODULES_JSON=<build folder>/std_module/modules.json`, which its CMake file does not set.

## The firmware

`check_firmware.py` has four parts, which `--parts` selects:

- `flags`: the sources, flags and generated files of `firmware`, `firmware-dev` and `firmware-debug`, which are CMake's
  `Release`, `RelWithDebInfo` and `Debug`.
- `options`: the same with each option set. CMake only configures builds of its own for that.
- `images`: the images of `firmware` and `firmware-dev`, which must have the same sections and symbols, of the same
  sizes and in the same memory, and [the same contents](#the-contents-of-images).
- `debug`: the code of each object of `firmware-debug`, whose image would not fit into the device's memory.

The images are not the same byte for byte, for two reasons:

- Robin sorts the objects in a library by name, and CMake has them as its files list them. ThinLTO imports functions in
  that order, which changes a few sizes by up to 48 bytes. The script shows these, and compares Robin's image with one
  of CMake's objects in Robin's order.
- Debug information has the names of folders, and ThinLTO has a hash of each module, by which it orders some constants
  and variables. So CMake's own images differ between two folders: in the order of constants, in the numbers in the names
  of switch tables, and in the offsets that three functions use, `readSettings`, `resetSettings` and `writeSettings` of
  `FlashStorage`. That can make `resetSettings` 4 bytes longer or shorter, and `.text`
  up to 16, since what follows it is aligned.

Each build also has its own names for the files of its batches. Clang 23.1.0 names a few functions of 4 bytes after them,
`_GLOBAL__sub_I_…`, which the script takes as the same.

It links with one thread, but for ThinLTO. The `ld.lld` of toolchain v30, 23.1.0, corrupts its own memory in some links of the firmware
when it uses more, with CMake's libraries too: it aborts, or keeps functions that nothing uses.

### The contents of images

The same things are at other addresses in the two images. So the script links each a second time with `--emit-relocs`,
which keeps the list of all places that have an address. That must give the same bytes. It then compares, for each
symbol, the bytes without those addresses, and what each address leads to: a symbol and an offset, or the contents of
what has no name, such as most strings. It also compares how each function is unwound, and the few pieces of assembly
that no symbol covers.

This is not compared:

- the addresses themselves, and so the order of things in memory;
- the instructions of the three functions of `FlashStorage` above: only what they refer to, and their sizes;
- the hash of the image (`.note.gnu.build-id`), and the space between things;
- debug information, which the device does not get.

## The firmware in an emulator

`check_screens.py` plays the screen tests on two images of the firmware, CMake's and Robin's, in the emulator
[delugemu](https://github.com/SynthstromAudible/delugemu), and compares the display, the pads, the LEDs and the MIDI
output at each step:

```sh
python3 robin/compare/check_screens.py --delugemu <checkout> --cards <folder> --cmake <one>/deluge.elf --robin-image <other>/deluge.elf
```

It needs a checkout of delugemu that has been built, and the memory cards for the tests. Most of those are not in
the repository. `--cards` says where they are, and the script leaves out the tests that lack
theirs.

Two images of the same code are not alike to the millisecond, so a text that scrolls may be a few dots further in one of
them. The script allows for that, asks that both looked the same at some time around each step, and if not, plays the
test on CMake's image again, a few milliseconds later. Three tests show the rows of a new kit, which get random colours;
there it only compares which pads are lit. By default it plays the tests of up to 15 seconds. The emulator does not tell
how fast the code is on the device, and nothing here listens to the sound.

## With sanitizers

CMake's build with UndefinedBehaviorSanitizer has 297 of the specs, which all pass with Robin too. The others are only in
Robin's build, and CMake has no specs with AddressSanitizer. Some of those fail, since they find this in the code or in
the specs themselves. `check_sanitized.py` fails for any other, and for one of these that passes:

| Where | What | Tests |
|---|---|---|
| `src/project/document.cpp` | Converts an infinite tempo to an integer | Seven that load a document |
| `src/deluge/bench/raw_ops.h` | A stand-in for a device instruction doubles too large a number | `dsp_diff_O0`, `dsp_diff_O2` |
| `src/base/log/host_sink.cpp` | Reads a record that is gone by then | `base_profile_spec` |
| `src/deluge/storage/file_reader.cpp` | A file's contents are never freed | `song_preview_decode_spec` |
| `tests/support/mocks/mock_slicer_env.cpp` | As above, for the environment it stands in for | `slicer_preview_spec` |
| the spec itself | As above | `retire_list_spec` |
| the spec itself | Reads a temporary object that is gone | `bench_runner_spec` |
| the spec itself | Frees aligned memory as if it were not | `delay_arena_spec` |
| the spec itself | Gives `memcpy` a null pointer | `notices_spec` |
| the spec itself | Takes a small buffer for a larger object | `shell_host_ui_buttons_spec` |

AddressSanitizer's build leaves out the checks for alignment, shifts and `vptr`, as CMake's does for the app.

## Differences in the flags

One of CMake's tests is left out: `layer_rules` checks the CMake files themselves. CMake gives some headers to every
target, where Robin's manifests list them for those that use them.

The scripts read these tables, and fail for any other difference in the flags. "Where" has the sources that a row is
about, by patterns in which `*` stands for anything: `main of *` is the main file that a program of specs gets.

The order of flags counts too, where they are about the same: `-W` flags of the same warning and the groups of warnings
around them, `-f` and `-m` flags of one name, definitions of one macro, and folders of headers that both have a file of
the same name. A folder that only one of the builds names must not hide a header of another folder.

### For a computer

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `--no-default-config` | Robin | all | The user's clang configuration must not change the result |
| `-resource-dir *` | Robin | all | Clang's own headers, by a path that is the same in every checkout |
| `-Xclang -fmodule-file-home-is-cwd` | Robin | all | Keeps absolute paths out of BMIs |
| `-no-canonical-prefixes` | Robin | all | Clang names the libraries beside it by a path that is the same in every checkout |
| `-fdebug-compilation-dir=.` | Robin | all | Keeps absolute paths out of debug information |
| `-mno-incremental-linker-compatible` | Robin | all | Leaves the time out of objects for Windows; changes nothing in others |
| `-isystem clang/share/libc++/v1` | Robin | all but `*.c`, `*.s`, `*.S` | For a Mac's `import std`; elsewhere there is no such folder |
| `-fmodule-file=*` | Robin | all but `*.c`, `*.s`, `*.S` | CMake passes these in a response file |
| `-fmodule-output=*` | Robin | `*.cppm` | As above |
| `-x c++-module` | Robin | `*.cppm` | As above |
| `-fmodules-reduced-bmi` | Robin | `*.cppm` | Clang's default, spelled out |
| `-iquote .` | CMake | all | A batch names its sources from the root |
| `-x c` | Robin | `*.c` | CMake runs `clang` for C, and Robin `clang++` |
| `-DIN_HARDWARE_DEBUG=1` | Robin | `src/effects/*` | `effects` gets it from `dsp_fixed`, which CMake only links; `effects` does not read it |
| `-mfma` | Robin | `src/dsp/fp/*.cppm` | `dsp_fp_fma` compiles the modules with it too. CMake's variant takes them from the plain library |
| `-I tests/support/mocks` | CMake | `tests/unit/instruments/classic/drawing/*`, `tests/unit/dsp/alloc_seams.cpp`, `main of classic_drawing_*` | The drawing specs get it from a library they only link, and do not use it |
| `-I third_party/printf` | CMake | `tests/unit/instruments/classic/drawing/*`, `tests/unit/dsp/alloc_seams.cpp`, `main of classic_drawing_*` | As above |
| `-I generated` | CMake | `src/synth/*`, `tests/unit/instruments/classic/drawing/*`, `tests/unit/dsp/*`, `main of *`, `src/deluge/bench/analog_drum_voicing.cpp`, `src/deluge/bench/layered_drum_voicing.cpp`, `src/deluge/processing/metronome/metronome.cpp`, `src/storage/sample/convert/shim.cpp` | The synth contracts (`synth_source`, `synth_engine`, `synth_voice`) and `dsp_fp` get it from a library they only link, and do not use it |
| `-isystem fetch/etl/include` | CMake | `src/app/*`, `src/commands/*`, `src/dsp/*`, `src/synth/*`, `src/ui/*`, `src/project/*`, `src/base/*`, `src/music/*`, `src/effects/*`, `src/serialization/*`, `src/instruments/*`, `src/midi/*`, `src/note_devices/*`, `src/plugin/*`, `src/host/*`, `src/storage/*`, `src/deluge/gui/l10n/*`, `src/deluge/util/*`, `src/deluge/bench/*`, `src/deluge/processing/*`, `src/deluge/storage/*`, `generated/*`, `fetch/*`, `third_party/*`, `tests/*`, `robin/*` | It gives this to everything. Here, those that use it list `etl` |
| `-isystem third_party` | CMake | `src/app/*`, `src/commands/*`, `src/dsp/*`, `src/ui/*`, `src/project/*`, `src/synth/*`, `src/base/*`, `src/music/*`, `src/effects/*`, `src/serialization/*`, `src/instruments/*`, `src/midi/*`, `src/note_devices/*`, `src/plugin/*`, `src/host/*`, `src/storage/*`, `src/deluge/gui/l10n/*`, `generated/*`, `fetch/*`, `third_party/*`, `tests/*`, `robin/*`, `src/deluge/util/*`, `src/deluge/bench/*`, `src/deluge/processing/*`, `src/deluge/storage/*`, `tools/*` | As above, for `third_party` |
| `-isystem third_party/clap` | CMake | `src/dsp/*`, `src/ui/*`, `src/synth/*`, `src/instruments/modern/audio/*`, `src/instruments/classic/types.cppm`, `src/instruments/classic/types/*`, `src/instruments/classic/state.cppm`, `src/instruments/classic/state/*`, `src/instruments/classic/params.cppm`, `src/instruments/classic/patch.cppm`, `src/instruments/classic/patch/*`, `src/base/*`, `src/music/*`, `src/serialization/*`, `src/midi/*`, `src/note_devices/*`, `src/storage/*`, `generated/*`, `fetch/*`, `third_party/*`, `tests/*`, `robin/*`, `src/deluge/util/*`, `src/deluge/bench/*`, `src/deluge/processing/*`, `src/deluge/storage/*` | As above |
| `@*.modmap` | CMake | all but `*.c`, `*.s`, `*.S` | The response file with the modules |
| `-DCMAKE_INTDIR=*` | CMake | all | Nothing reads it |
| `-fcolor-diagnostics` | CMake | all but `*.s`, `*.S` | Changes messages only |
| `-g` | CMake | all | The later `-ggdb3` replaces it |

### For the specs

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-Werror=switch` | CMake | `tests/*`, `main of *`, `src/app/*`, `src/deluge/*`, `src/ui/scenes/*` | `deluge_project` passes its own warnings on to everything that links it |
| `-Werror=write-strings` | CMake | `tests/*`, `main of *`, `src/app/*`, `src/deluge/*`, `src/ui/scenes/*` | As above |
| `-Wno-psabi` | CMake | `tests/*`, `main of *`, `src/app/*`, `src/deluge/*`, `src/ui/scenes/*` | As above |
| `-Wno-unused-parameter` | CMake | `tests/*`, `main of *`, `src/app/*`, `src/deluge/*`, `src/ui/scenes/*` | As above |
| `-Wnull-dereference` | CMake | `tests/*`, `main of *`, `src/app/*`, `src/deluge/*`, `src/ui/scenes/*` | As above |
| `-Wparentheses` | CMake | `tests/*`, `main of *`, `src/app/*`, `src/deluge/*`, `src/ui/scenes/*` | As above |
| `-Wsequence-point` | CMake | `tests/*`, `main of *`, `src/app/*`, `src/deluge/*`, `src/ui/scenes/*` | As above |
| `-W*` | Robin | `src/instruments/classic/audio/modulation.cppm`, `src/instruments/classic/audio/modulation/*.cppm` | CMake's `synth_link_test` compiles these modules itself, without the flags of their library. Robin's takes them from the library |
| `-fno-lto` | Robin | `src/instruments/classic/audio/modulation.cppm`, `src/instruments/classic/audio/modulation/*.cppm` | As above |
| `-finline-functions` | Robin | `src/instruments/classic/audio/modulation.cppm`, `src/instruments/classic/audio/modulation/*.cppm` | As above |

### For the device's processor

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-static` | CMake | all | Only when compiling, where it means the same as `-fno-pie` |
| `-fno-pie` | Robin | all | As above |
| `--target=arm-linux-gnueabihf` | Robin | `*.s`, `*.S` | For assembly, CMake writes it as two arguments |
| `-target` | CMake | `*.s`, `*.S` | As above |
| `arm-linux-gnueabihf` | CMake | `*.s`, `*.S` | As above |
| `-x assembler` | Robin | `*.s` | CMake runs the preprocessor on `.s` files too, which have nothing for it |
| `-x assembler-with-cpp` | CMake | `*.s` | As above |
| `-Wno-unused-command-line-argument` | Robin | `*.s`, `*.S` | Only for assembly, which has no use for many flags |
| `-DDELUGE_LOG_FLOOR=0` | Robin | `tests/*`, `main of *`, `src/deluge/*` | The rule for specs lists the library `log`, which CMake does here only for those that use it |
| `-isystem fetch/etl/include` | Robin | `tests/*`, `main of *`, `src/deluge/*` | As above, for `etl` |
| `-std=gnu++26` | Robin | `fetch/*` | One standard for all, so that they can share `import std`. CMake builds CppSpec and argon with an older one |
| `-std=gnu++23` | CMake | `fetch/*` | As above |
| `-isystem std_overlay` | Robin | `fetch/*`, `tests/support/spec_main.cpp` | As above: what std_overlay adds to the standard library for C++26 |
| `-include generated/prelude.h` | Robin | `fetch/*`, `tests/support/spec_main.cpp` | As above |

### For the app

CMake gives these folders to every target. Robin's manifests list them for those that use them.

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-I include` | CMake | `generated/*`, `fetch/*`, `src/base/*`, `third_party/*`, `src/ui/l10n*`, `src/storage/files/*`, `src/synth/source.cppm`, `src/synth/engine.cppm`, `tests/support/*`, `robin/*` | It gives this to everything. Robin gives it with a library that holds headers there; the two synth contracts import only the standard library |
| `-I src/base/*/include` | CMake | `src/commands/*`, `src/dsp/*`, `src/ui/*`, `src/project/*`, `src/synth/*`, `src/base/*`, `src/music/*`, `src/effects/*`, `src/serialization/*`, `src/instruments/*`, `src/midi/*`, `src/note_devices/*`, `src/plugin/*`, `src/host/*`, `src/storage/*`, `src/deluge/gui/l10n/*`, `generated/*`, `fetch/*`, `third_party/*`, `tests/*`, `robin/*` | As above |
| `-I src/storage/*/include` | CMake | `src/commands/*`, `src/dsp/*`, `src/ui/*`, `src/project/*`, `src/synth/*`, `src/base/*`, `src/music/*`, `src/effects/*`, `src/serialization/*`, `src/instruments/*`, `src/midi/*`, `src/note_devices/*`, `src/plugin/*`, `src/host/*`, `src/storage/*`, `src/deluge/gui/l10n/*`, `generated/*`, `fetch/*`, `third_party/*`, `tests/*`, `robin/*` | As above |
| `-I src/platform/host/include` | CMake | all | There is no such folder |
| `-I cmake/app` | CMake | all | It has no headers |

### For the app with SIMDe

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-I src/platform/host/compat` | CMake | `src/commands/*`, `src/dsp/*`, `src/ui/*`, `src/project/*`, `src/synth/*`, `src/base/*`, `src/music/*`, `src/effects/*`, `src/serialization/*`, `src/instruments/*`, `src/midi/*`, `src/note_devices/*`, `src/plugin/*`, `src/host/*`, `src/storage/*`, `src/deluge/gui/l10n/*`, `generated/*`, `fetch/*`, `third_party/*`, `tests/*`, `robin/*` | It gives this to everything, for `<arm_neon.h>` by SIMDe |
| `-I fetch/simde` | CMake | `src/commands/*`, `src/dsp/*`, `src/ui/*`, `src/project/*`, `src/synth/*`, `src/base/*`, `src/music/*`, `src/effects/*`, `src/serialization/*`, `src/instruments/*`, `src/midi/*`, `src/note_devices/*`, `src/plugin/*`, `src/host/*`, `src/storage/*`, `src/deluge/gui/l10n/*`, `generated/*`, `fetch/*`, `third_party/*`, `tests/*`, `robin/*` | As above |
| `-I fetch/simde/simde` | CMake | `src/commands/*`, `src/dsp/*`, `src/ui/*`, `src/project/*`, `src/synth/*`, `src/base/*`, `src/music/*`, `src/effects/*`, `src/serialization/*`, `src/instruments/*`, `src/midi/*`, `src/note_devices/*`, `src/plugin/*`, `src/host/*`, `src/storage/*`, `src/deluge/gui/l10n/*`, `generated/*`, `fetch/*`, `third_party/*`, `tests/*`, `robin/*` | As above |

### For the plugins

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-Ddeluge_*_EXPORTS` | CMake | `tools/*` | Nothing reads it |
| `-std=gnu++26` | Robin | `fetch/argon/*` | All modules have the same standard. Here, CMake builds argon's with an older one |
| `-std=gnu++23` | CMake | `fetch/argon/*` | As above |
| `-isystem std_overlay` | Robin | `fetch/argon/*` | As above: what std_overlay adds to the standard library for C++26 |
| `-include generated/prelude.h` | Robin | `fetch/argon/*` | As above |

### For the device

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `--no-default-config` | Robin | all | The user's clang configuration must not change the result |
| `-resource-dir *` | Robin | all | Clang's own headers, by a path that is the same in every checkout |
| `-Xclang -fmodule-file-home-is-cwd` | Robin | all | Keeps absolute paths out of BMIs |
| `-no-canonical-prefixes` | Robin | all | Clang names the libraries beside it by a path that is the same in every checkout |
| `-fdebug-compilation-dir=.` | Robin | all | Keeps absolute paths out of debug information |
| `-mno-incremental-linker-compatible` | Robin | all | Leaves the time out of objects for Windows; changes nothing in others |
| `-isystem runtimes/share/libc++/v1` | Robin | all but `*.c`, `*.s`, `*.S` | Holds the `std/*.inc` files; CMake gives it to the `std` modules only |
| `-fmodule-file=*` | Robin | all but `*.c`, `*.s`, `*.S` | CMake passes these in a response file |
| `-fmodule-output=*` | Robin | `*.cppm` | As above |
| `-x c++-module` | Robin | `*.cppm` | As above |
| `-fmodules-reduced-bmi` | Robin | `*.cppm` | Clang's default, spelled out |
| `@*.modmap` | CMake | all but `*.c`, `*.s`, `*.S` | That response file |
| `-isystem third_party` | CMake | `src/base/*` | `base` includes nothing from it |
| `-isystem third_party/clap` | CMake | `src/base/*` | `base` includes nothing from it |
| `-iquote .` | CMake | all | A batch names its sources from the root |
| `-DCMAKE_INTDIR=*` | CMake | all | Nothing reads it |
| `-fmacro-prefix-map=*` | CMake | all | Robin compiles with relative paths, so there is no prefix to remove |
| `-fcolor-diagnostics` | CMake | all but `*.s`, `*.S` | Changes messages only |
| `-fansi-escape-codes` | CMake | all but `*.c`, `*.s`, `*.S` | Changes messages only |
| `-fmessage-length=0` | CMake | all | Changes messages only |
| `-fdiagnostics-parseable-fixits` | CMake | all | Changes messages only |
| `-g` | CMake | all | The later `-ggdb3` replaces it |

### For the firmware

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-I cmake/src/deluge` | CMake | `src/deluge/*`, `src/app/*`, `src/storage/sample/convert/shim.cpp` | It has no headers |
| `-isystem third_party` | CMake | `src/app/*`, `src/commands/*`, `src/dsp/*`, `src/ui/*`, `src/project/*`, `src/synth/*`, `src/base/*`, `src/music/*`, `src/effects/*`, `src/serialization/*`, `src/instruments/*`, `src/midi/*`, `src/note_devices/*`, `src/host/*`, `src/storage/*`, `src/deluge/gui/l10n/*`, `generated/*`, `fetch/*`, `third_party/*`, `src/platform/*`, `src/deluge/bench/compressor_cases.cpp`, `src/deluge/bench/delay_cases.cpp`, `src/deluge/bench/delay_feedback_cases.cpp`, `src/deluge/bench/filter_cases.cpp` | These include nothing from it |
| `-isystem third_party/clap` | CMake | `src/dsp/*`, `src/ui/*`, `src/music/*`, `src/base/*`, `src/synth/*`, `src/instruments/modern/audio/*`, `src/instruments/classic/types.cppm`, `src/instruments/classic/types/*`, `src/instruments/classic/state.cppm`, `src/instruments/classic/state/*`, `src/instruments/classic/params.cppm`, `src/instruments/classic/patch.cppm`, `src/instruments/classic/patch/*`, `src/midi/*`, `src/note_devices/*`, `src/serialization/*`, `src/platform/*`, `src/storage/*`, `third_party/*`, `generated/*`, `src/deluge/bench/compressor_cases.cpp`, `src/deluge/bench/delay_cases.cpp`, `src/deluge/bench/delay_feedback_cases.cpp`, `src/deluge/bench/filter_cases.cpp` | As above |
| `-I generated` | CMake | `src/storage/sample/convert/shim.cpp` | It includes nothing from it |
| `-isystem fetch/etl/include` | CMake | `src/storage/sample/convert/shim.cpp` | As above |
| `-std=gnu++26` | Robin | `fetch/argon/*` | All modules have the same standard. CMake builds argon's with an older one |
| `-std=gnu++23` | CMake | `fetch/argon/*` | As above |
| `-isystem std_overlay` | Robin | `fetch/argon/*` | As above: what std_overlay adds to the standard library for C++26 |
| `-include generated/prelude.h` | Robin | `fetch/argon/*` | As above |
| `-x c` | Robin | `*.c` | It calls `clang++` for C too |
| `-x assembler` | Robin | `*.s` | CMake runs the preprocessor on `.s` files too, which have nothing for it |
| `-x assembler-with-cpp` | CMake | `*.s` | As above |
| `-Wno-unused-command-line-argument` | Robin | `*.s`, `*.S` | Only for assembly, which has no use for many flags |
| `-Wno-unknown-warning-option` | Robin | `*.s`, `*.S` | Only for assembly, as above |
| `-funwind-tables` | Robin | `*.s`, `*.S` | As above |

### For the firmware's development and debug builds

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-DIN_HARDWARE_DEBUG=1` | Robin | `src/effects/*` | `effects` gets it from `dsp_fixed`, which CMake only links; `effects` does not read it |

### For the optimized firmware

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-flto=thin` | Robin | `*.S` | Only for assembly, which has no use for it |

### For the firmware with checks for undefined behaviour

In CMake's build, the flags of these checks take the place of those that a source has for itself. Robin adds them.

| Flag | Who passes it | Where | Why |
|---|---|---|---|
| `-fno-lto` | Robin | `src/deluge/*` | The memory functions, and the code that runs from SDRAM, must not be left to LTO |
| `-flto=thin` | CMake | `src/deluge/*` | As above |
| `-Oz` | Robin | `src/deluge/*` | Only for sources that are for size, in folders other than the default ones |
| `-O2` | CMake | `src/deluge/*` | As above |
