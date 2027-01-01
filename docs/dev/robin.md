# Building with Robin

[Robin](https://github.com/FirestormAudio/robin-build) builds the C++ code of the firmware, the unit specs, the app for
a computer and the plugins, from the same sources and with the same flags as CMake. `./dbt` uses CMake unless told
otherwise: Robin is a second way to build, and neither touches what the other has built.

```sh
robin list                                                 # the builds and options there are
./dbt build --robin                                        # the firmware: .robin/out/firmware/deluge.uf2
robin test specs                                           # the unit specs
```

## Setting it up

1. Install the version of Robin that this checkout needs, which `robin/VERSION` names. Rust has to be installed:

   ```sh
   cargo install --locked --git https://github.com/FirestormAudio/robin-build --rev $(cat robin/VERSION)
   ```

   `./dbt` runs the `robin` on `PATH` or in `~/.cargo/bin`, where this puts it, or the one that `DELUGE_ROBIN` names.
2. For the firmware, have the toolchain that `./dbt` downloads on its first run. Robin takes the one in
   `toolchain/current`, or in a worktree its clone's, if `DBT_TOOLCHAIN_PATH` names the clone, as for `./dbt`.
   `DELUGE_LLVM_ROOT` names another Clang.
3. For what runs on a computer, Robin takes the Clang in `DELUGE_HOST_LLVM`, else the one in `DELUGE_LLVM_ROOT`, as
   `./dbt` does, else Clang 23.1 or newer in `/usr`. With `DELUGE_LLVM_ROOT` set, CMake and Robin build the specs with
   one compiler.

Robin keeps what it builds in `.robin/`, and a cache that all checkouts share in your user's cache folder. A second
worktree takes from there what the first has compiled. It has no use for `DELUGE_COMPILE_CACHE`.

## The firmware

| Build | CMake's configuration |
|---|---|
| `firmware` | `Release` |
| `firmware-dev` | `RelWithDebInfo`: as fast, with logging |
| `firmware-debug` | `Debug`. The image would not fit into the device's memory, so this only shows that all of it compiles |

`./dbt build --robin` makes `firmware`, and `./dbt build relwithdebinfo --robin` makes `firmware-dev`. More arguments go
to `cargo build`, as without `--robin`. `./dbt run` and `./dbt gdb` still use CMake's image; `./dbt run --file
.robin/out/firmware/deluge.elf` loads Robin's.

It runs `robin build firmware:image`, which also works by itself. Robin compiles the code and lists it in
`.robin/out/firmware/app.link.json`. Then `image`, a [product][products] in `robin.toml`, runs `robin/image.py`: Cargo
links that list with the Rust half, and the script runs the checks that `./dbt build` runs on an image, and writes
`deluge.elf`, `.hex` and `.uf2`. Robin shows what Cargo and the script say once they are done. If anything fails, there
is no image at all, not even the last one. `DELUGE_CARGO_ARGS` has more arguments for `cargo build`.

`robin build firmware:app` only compiles. `robin build firmware`, without a name, makes the image and the libraries that
only other programs use. For the builds of the app and the plugins, name the target, as below.

[products]: https://github.com/FirestormAudio/robin-build/blob/main/docs/manifest.md#products

`--option` changes a build, as in `robin build firmware-dev:image --option log_floor=info`:

| Option | CMake's name | What it does |
|---|---|---|
| `log_floor` | `DELUGE_LOG_FLOOR` | The lowest log level compiled in |
| `audit` | `DELUGE_CONTRACT_AUDIT_DEVICE` | Runs the contracts' audits |
| `release_type` | `RELEASE_TYPE` | `dev`, `nightly`, `alpha`, `beta`, `rc` or `release` |
| `matrix_debug` | `ENABLE_MATRIX_DEBUG` | Logs presses of pads. Its code does not compile at present, with CMake either |
| `voice_budget_percent` | `DELUGE_VOICE_BUDGET_PERCENT` | How much of the time rendering may take before voices are replaced |
| `debug_opt_level` | `DELUGE_DEBUG_OPT_LEVEL` | Optimization of `firmware-debug`, without the `-O` |
| `device_ubsan` | `DELUGE_UBSAN` | Checks for undefined behaviour |
| `ubsan_dirs` | `DELUGE_UBSAN_SOURCE_DIRS` | Where: folders of `src/deluge`, as in `"memory;model/clip"` |
| `dsp_bench` | `DELUGE_DSP_BENCH` | Runs the DSP benchmarks at the start |
| `dsp_bench_cases` | `DELUGE_DSP_BENCH_CASES` | Which list of them |
| `dsp_bench_only`, `dsp_bench_skip` | `DELUGE_DSP_BENCH_ONLY`, `_SKIP` | Which of that list, by parts of their names |
| `wfm_chunk` | `DELUGE_WFM_CHUNK` | The block length of the Wavetable FM benchmark |
| `runtime_check` | `DELUGE_RUNTIME_CHECK` | Checks the runtime before the benchmarks |
| `stream_bench` | `DELUGE_STREAM_BENCH` | Runs the streaming benchmark, which needs `log_floor=trace` |
| `stream_bench_song_a`, `stream_bench_song_b` | `DELUGE_STREAM_BENCH_SONG_A`, `_B` | The two songs it plays |
| `wavetable_load_bench` | `DELUGE_WAVETABLE_LOAD_BENCH` | Checks how wavetables load |

CMake's `DELUGE_ANALYZER` has no counterpart, and the runtimes are always the `llvm` ones.

## Tests

| Command | What it runs |
|---|---|
| `robin test specs` | The unit specs, on Linux |
| `robin test specs-mac` | The same on a Mac with an ARM processor and macOS 26 or newer |
| `robin test specs-arm` | The same for the device's processor, in `qemu-arm`. Needs the GCC cross compiler for `arm-linux-gnueabihf` |
| `robin test log-round-trip-arm log_round_trip_device` | The log records in the device's form. This build is only for that one test |
| `robin test specs-ubsan`, `specs-asan`, `stress` | With UndefinedBehaviorSanitizer, AddressSanitizer, ThreadSanitizer. In the first two, some specs fail for what they find; `robin/compare/README.md` lists them |

`robin test specs clip_schema_spec` runs the specs whose names contain that. The other tests of
[the test registry](../../tests/README.md) are `./dbt test`'s, which builds with CMake.

## The app and the plugins

`host-app` is the whole app with the scenarios that drive it, and `host-app-arm`, `-asan`, `-cov` and `-tsan` are the
same for the device's processor, with sanitizers or with coverage. Cargo links it into a simulator from Robin's list.
For `host-app`, the product `simulator` does that:

```sh
robin build host-app:simulator                             # .robin/out/host-app/golden_vt_render
robin build clap:deluge-modern clap:deluge-fx              # .robin/out/clap/deluge-modern.clap and deluge-fx.clap
```

For the others, build the list, as in `robin build host-app-asan:host_app`, and run Cargo with it:

```sh
DELUGE_HOSTAPP_LINK_LIST=$PWD/.robin/out/<build>/host_app.link.json cargo build -p golden_vt_render --profile harness
```

Each takes more than that. `scripts/tasks/test_builds.py` does the same for `./dbt test`:

| Build | More arguments for Cargo | More variables |
|---|---|---|
| `host-app-arm` | `--target armv7-unknown-linux-gnueabihf` | `CARGO_TARGET_ARMV7_UNKNOWN_LINUX_GNUEABIHF_LINKER=arm-linux-gnueabihf-gcc`, and `CFLAGS_armv7_unknown_linux_gnueabihf` and `CXXFLAGS_…` with `ARM_CPU_FLAGS` of that script |
| `host-app-asan` | `--features asan` | `CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER=` the `bin/clang` of the host Clang above, for the sanitizers' runtime |
| `host-app-cov` | `--features coverage` | The same, for the profile runtime |

Give each a `CARGO_TARGET_DIR` of its own, or they replace each other's simulator. `host-app-tsan` is only for seeing
that the app compiles that way.

## Changing what is built

The `robin.toml` beside the code says what a folder's library or program is made of and which libraries it uses, as its
`CMakeLists.txt` does. Until CMake is gone, both need each change. CI's two Robin jobs fail if the firmware or the unit
specs have a source or a flag in only one of them:

- A new source file needs nothing where the `robin.toml` has a pattern such as `*.cpp`, and a line where it lists files.
  All of `src/deluge` is a pattern, but for `bench`.
- A library that imports a module of another has to list it in `deps`. `robin check` finds where one does not, in all
  builds and without compiling, and `robin check --fix` adds what is missing. CI runs it for some of the builds.
- `src/deluge/sdram_sources.txt` is the one list of what runs from SDRAM, for both.
- The compilers, builds, options and fetched libraries are in the root `robin.toml`; `robin/` has the scripts and the
  rule `specs`, which makes a program and its tests from a folder of specs.

`robin compdb <build>` writes `compile_commands.json` for editors and clangd. `robin query <build> <target>` prints the
flags of each source, and `robin why <build>` says why something was built again. `robin/compare/` has scripts that check
that both builds are still alike, and a README.
