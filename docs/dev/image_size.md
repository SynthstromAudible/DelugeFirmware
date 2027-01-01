# Device image size

Where the device image's on-chip SRAM goes, and the levers that shrink it, each measured by building the image. The
image (code, read-only data, initialised data and `.bss`) lives in the RZ/A1L's 2.875 MB of on-chip SRAM, and whatever
it leaves over becomes the internal heap. Measured on 2026-10-11 at `10e2f7133`. Every figure in
[Measured levers](#measured-levers) comes from a full `dbt build RelWithDebInfo`. Figures marked *estimate* do not.
Every figure here is for the `gnu` runtimes: newlib, libgcc and libstdc++. With the default `llvm` runtimes (picolibc
and libc++), the SRAM heap measured 128,352 B against `gnu`'s 227,568 B at the same commit. Most of the difference is
libc++ header code compiled at the app's flags: `std::sort`'s introsort instantiations (+64.5 KB) and other `std`
templates (+57.8 KB), against −18.2 KB of exception handling and RTTI and −5.9 KB of C library.

## Measuring

- **Section sizes:** `llvm-size -A -d build/RelWithDebInfo/deluge.elf`.
- **Headroom:** the SRAM heap, `__sram_heap_end - __sram_heap_start` (`0x202EBFC0`, the RTT reserve, minus the start).
  The heap starts after the C++ constructor list, which ends the image (see [Applied](#applied)), and rza1l-hal
  ASSERTs at link time that it is not negative; `src/platform/device/linker/sdram_sections.x` ASSERTs that it is at
  least `__sram_heap_floor` (100 KiB; 80 KiB for an image that is never shipped, `build/device.rs`). The heap fills
  at boot whatever its size (`alloc_fast` falls back to SDRAM), so the floor guards speed, not memory: 131,248 B on
  2026-12-30. The audit below predates that layout: there, the HAL
  started the heap at the image end rounded up to 64 KB, the image had to end at or below `0x202E0000`, and headroom
  was `0x202E0000 - __exidx_end`. `./dbt test device-image` builds the shipping image as `dbt build relwithdebinfo`
  does and prints its heap and the margin over the floor; it is a pr-tier gate, so a change that grows SRAM past the
  floor or puts code the render reaches in SDRAM fails `dbt test` (CI builds only `Release`, which is smaller).
- **The flash slot:** `build/<config>/deluge.uf2` holds the image the loader places: a DAPP v2 header and its segments,
  SDRAM content deflated. Its `image_len` (header offset `0x10`) must fit the app slot, 2,883,584 B (`deluge-bsp`
  `flash::SLOT_LEN`); `cargo deluge uf2` refuses one that does not. See [The flash slot budget](#the-flash-slot-budget).
- **Attribution:** `llvm-nm -S --defined-only` for every sized symbol, then `llvm-symbolizer --no-inlines` on its
  address to find the source file. C++ is bucketed by source directory and Rust by crate (from the v0 mangling). Data
  symbols have no line info, so they are bucketed by name instead.
- **Variants:** each lever is a patch on the same base, built in a separate worktree. A worktree needs
  `DBT_NO_SYNC=1`, because `dbt` insists on a `.git` *directory*. A worktree's `__FILE__` strings are longer, so its
  base `.rodata` is 1.9 KB larger than the main tree's. Variants are compared against the worktree base.

The scripts are in `.superpowers/estate/size-audit/`: `classify.py` attributes symbols (its section ranges are
hard-coded, so update them from `llvm-size` first), `measure.sh` prints one result line per image, and `variants.sh`
applies, builds and measures named variants. Run a copy of `variants.sh`, not the file itself: bash reads a script as
it runs, so editing it mid-run replays part of it.

## Where the SRAM goes

The `10e2f7133` audit:

| Section | Size |
|---|---:|
| `.text` | 1,701 KB |
| `.rodata` | 509 KB |
| `.bss` (+ `.frunk_bss`) | 371 KB (+ 35 KB) |
| `.ARM.exidx` + `.ARM.extab` | 97 KB + 42 KB |
| `.data` | 41 KB |
| `.sdram_init` load copy (dead after boot) | 30 KB |

Headroom under `0x202E0000`: 41,400 B.

The largest contributors:

| What | SRAM | Notes |
|---|---:|---|
| `gui/` (ui, views, menu_item, context_menu) | ~440 KB | code; plus 73 KB of menu-item vtables in `.rodata` |
| `dsp::fixed` oscillator tables | 287 KB | band-limited saw/square tables; read per sample, keep in SRAM |
| libstdc++ template instantiations | 175 KB | thousands of small copies (`vector<T>::_M_fill_insert` per `T`, `_Rb_tree` per map) |
| Rust, all crates | 274 KB | see [Rust](#rust) |
| vtables (all) | 95 KB | 553 vtables, 295 of them menu items |
| `AudioEngine::reverb` | 128 KB | `.bss`; delay lines |
| `SD_DMA_BUF` | 64 KB | `.bss`; DMA target, must stay in SRAM |
| libc/runtime (no debug info) | 98 KB | see the shims lever below |

At the audit the app built with `-fno-inline-functions`, under which clang marks every definition `noinline`, so 5,910 functions are 4 bytes or less (4,108
of them libstdc++ accessors). Each pays a call at every use site. Not an `.ARM.exidx` entry each: lld merges identical
adjacent entries, so there are 10,125 entries for about 23,000 functions.

Duplicate crates are not a cost. `--gc-sections` drops unreferenced copies, which was shown in 2026-08 and still holds.

### A song's param sets

A loaded song's param sets are heap, not image, but they scale with the song. Every sound, kit and kit row holds an
unpatched set, from the fast (SRAM) heap; every arp owner holds an arp set (`ArpParamSet`, the arp's 16 params), from
SDRAM. On the device an `AutoParam` is 20 B, an unpatched set 608 B and an arp set 384 B. The arp's params used to be 16
slots of each unpatched set, so moving them to their own set took 320 B of SRAM off each unpatched set and put 384 B of
SDRAM on each arp owner.

The `heap_footprint` scenario prints a loaded song's param managers and sets:
`GOLDEN_SCENARIO=heap_footprint DRV_ARGS=<song file> build/cargo-harness/harness/golden_vt_render`. On the ten largest songs of the upgraded corpus (2026-11-27), with the device's sizes:

| Song | Unpatched sets | SRAM saved | Arp sets | SDRAM added |
|---|---:|---:|---:|---:|
| Kitchen Clave | 55 | 17,600 B | 54 | 20,736 B |
| Glitchy_2 | 38 | 12,160 B | 37 | 14,208 B |
| Moechakkafire | 20 | 6,400 B | 19 | 7,296 B |
| Weird | 19 | 6,080 B | 18 | 6,912 B |
| Ghosts.Ranko | 19 | 6,080 B | 18 | 6,912 B |
| Bedroom Beat | 15 | 4,800 B | 14 | 5,376 B |
| Sampling | 12 | 3,840 B | 0 | 0 B |
| Fmjam | 10 | 3,200 B | 9 | 3,456 B |
| 241217 Midi To Deluge Test 9 | 6 | 1,920 B | 5 | 1,920 B |
| SONG1 | 2 | 640 B | 1 | 384 B |

## Measured levers

Headroom each adds when applied alone to the base (39,480 B in the worktree):

| Lever | Gain | Notes |
|---|---:|---|
| `-Oz` on cold sources only | **+93.4 KB** | see below; hot code untouched |
| `-Wl,--icf=safe` | **+90.5 KB** | lld folds identical functions; link-only. `--icf=all` +91.6 KB, but can merge functions whose addresses are compared |
| Runtime shims | **+71.3 KB** | removes the demangler and all of newlib printf/stdio; see below |
| `-fignore-exceptions` | **+68.7 KB** | stand-in for an exception-free build; `.ARM.extab` 41.7 → 1.8 KB |
| Rust `opt-level = "z"` | **+41.5 KB** | Rust text −33 KB, C++ −12 KB |
| `-Os`, all C++ | +83.2 KB | slows the audio path too |
| `-Oz`, all C++ | +161.2 KB | slows the audio path too |
| `-finline-hint-functions` instead of `-fno-inline-functions` | **−18.0 KB** | worse: `.text` +52 KB; an inline threshold (lever 6) wins |
| `-fno-unwind-tables` (with `-fignore-exceptions`) | 0 | no-op on ARM EHABI, see below |

**All five recommended levers together** (`--icf=safe`, shims, `-fignore-exceptions`, Rust `"z"`, cold `-Oz`): headroom
goes from 39 KB to **386 KB** (+346.5 KB).

### Cold `-Oz`

Applied with per-source `COMPILE_OPTIONS` to `gui/`, `hid/`, `storage/`, `io/debug/`,
`model/{project_bridge,edits,action,consequence,favourite}/` and `processing/stem_export/`, plus `target_compile_options`
on `deluge_project` (except `lane_play.cpp`, the lane cursor the render steps, and `note_sequence.cpp`, the one
instantiation of the notes the render walks, which stay at `-O2`),
`deluge_serialization` and `deluge_music`. DSP, voices, playback, modulation and the clip model stay at `-O2`.

The `optsize`/`minsize` function attributes survive ThinLTO, so per-source levels work. They also travel with a header
template's copy: whichever copy the link keeps carries its source's level, so a template the render runs is
instantiated once in a speed-built source (`extern template`, as `note_sequence.h` does), and its searches avoid
`<algorithm>` templates a size-built source could instantiate first. An earlier `-Os` trial on the model libraries
saved only 2.7 KB because those libraries are small.

### Runtime shims

Three small definitions:

- `__gnu_cxx::__verbose_terminate_handler` traps. Today it pulls in libiberty's `__cxa_demangle` (32 KB) and
  `fputs`/`fwrite`.
- `std::__glibcxx_assert_fail` traps. It has 4 callers, and pulls in `fprintf` → `_vfprintf_r` → `_dtoa_r`.
- `snprintf` forwards to `vsnprintf_` from `eyalroz_printf`, which is already linked. Today the 4 app `snprintf` calls
  reach newlib's float `_svfprintf_r`. Every format in use (`%d`, `%s`, `%03d`, `%.4f`) is supported by
  `eyalroz_printf`. A production version could instead set `PRINTF_ALIAS_STANDARD_FUNCTION_NAMES_HARD` in
  `third_party/printf/printf.h`.

In production, the traps should report through `deluge::contract`, not `__builtin_trap`.

### Exceptions

Every C++ TU builds with exceptions on. They are used to report allocation failure: the SDRAM, fast and external
allocators `throw deluge::exception::BAD_ALLOC`, and about 40 files catch it. `-fignore-exceptions` drops the landing
pads and the LSDAs, which approximates the saving from converting those sites to returned errors (`std::expected` or a
null check).

On ARM EHABI, LLVM emits an `.ARM.exidx` entry for every function whatever the flags, so `-fno-unwind-tables` changes
nothing. A true `-fno-exceptions` build marks functions `nounwind`, so their entries become `CANTUNWIND`, and lld
merges adjacent identical `CANTUNWIND` entries. With no unwinder left, `.ARM.exidx` could be discarded outright. That
is up to a further ~87 KB (*estimate*). Nothing else reads the tables: the fault reporter scans the stack for code
addresses.

### The scenes in the device image

Linking `deluge_ui_shell`, `deluge_ui_scenes`, `deluge_ui_scenes_bind` and the `gui/ui/shell_*` guest beside the legacy
menu, measured on `RelWithDebInfo`:

| | Before (`f882c6678`) | After |
|---|---:|---:|
| SRAM heap | 264,784 B | **127,088 B** |
| `.text` | 1,615,676 B | 1,798,528 B |
| `.rodata` | 509,052 B | 442,956 B |
| `.bss` | 327,380 B | 327,876 B |
| `.ARM.extab` + `.ARM.exidx` | 130,192 B | 146,612 B |
| `.sdram_init` | 72,612 B | 269,556 B |

- SDRAM content costs no SRAM: the loader places it before the app starts (see
  [The flash slot budget](#the-flash-slot-budget)).
- In `.sdram_init`: the scenes' menu node and cell tables (118,795 B, `deluge::ui::scenes::menu`, ASSERTed over 64 KB), the
  scenes' vtables, and the code of the sources `src/deluge/sdram_sources.txt` lists (`libdeluge_app_gui.a`: `gui/`,
  with the guest's `gui/ui/shell_*`, and the interaction-tier engines in `storage/` and `model/`). In `.sdram_bss`: `shellHostUI` (25.7 KB) and the scenes' statics (13 KB). The UI tier alone reads any of them.
- The scenes' and shell's own code now runs from SDRAM too, with the rest of `deluge::ui` (see
  [Placement by library](#placement-by-library)).
- Deleting the legacy menu, measured on `RelWithDebInfo` from `c5b0f7e0d`: the SRAM heap 556,784 B -> 584,592 B
  (+27,808 B). By then the GUI's code ran from SDRAM, so most of what left was SDRAM content: `.sdram_init`
  783,096 B -> 581,928 B, the SDRAM text 420,138 B ->
  289,610 B, and the vtable region 68,172 B -> 1,412 B, the scenes' alone. In SRAM: `.text` -3,332 B, `.rodata`
  -6,872 B, `.ARM.extab` + `.ARM.exidx` -15,684 B, `.bss` -1,248 B, `.data` -704 B.

## Placement waste

Read off the linker scripts and the image's symbols. The loader item is built (see
[Applied](#applied)); the others are not:

- **The heap start is rounded up to 64 KB.** rza1-rt's `link_rtt.x` (deluge-sdk) does `. = ALIGN(0x10000); end = .;
  __sram_heap_start = end;`. The heap does not need the rounding. Starting the heap at the unrounded image end returns 0–64 KB (41 KB at `10e2f7133`). It also moves the
  image ceiling from `0x202E0000` to the RTT reserve at `0x202EBFC0`. The `code_end` metadata can keep the rounded
  value.
- **SDRAM content is placed by the loader.** `.sdram_init` and `.sdram_exidx` load at their SDRAM addresses; the
  app-loader decodes each segment of the DAPP image there, checks its CRC and cleans the caches before it branches
  (deluge-sdk `deluge_loader::place`). Anything moved to SDRAM frees its SRAM bytes in full and costs flash-slot bytes,
  deflated.
- **SDRAM can run code.** The MMU maps it executable and write-back cached (section attribute `0x1DEE`, XN = 0). The
  `PLACE_SDRAM_TEXT` "problems with execution from SDRAM" note in `board_config.h` dates from the legacy BSP. The
  loader cleans the caches and invalidates the I-cache before the branch.
  Cold code (menus, browsers, song load/save) could move there. Code moved to SDRAM costs no SRAM.
- **Data that could move to SDRAM:** about 47 KB of `deluge_platform_device::channel` task pools and staging buffers (cold,
  not DMA targets; same treatment as `EFATFS_ARENA`), and the efatfs `HANDLES` table (10 KB of `.data`). Reverb's
  128 KB of delay lines is a bench question: random-access taps through the L2.

## The flash slot budget

The app slot holds the image the loader places (2,883,584 B). SRAM segments are stored raw where deflate does not
shrink them; SDRAM segments are deflated. Read off the RelWithDebInfo ELFs and `.uf2` (both benches off) of next
`80630bf81` and of the placed image at `ea5a99056`:

| | Before (`80630bf81`) | After (placed, `ea5a99056`) |
|---|---:|---:|
| SRAM heap | 556,048 B | 564,544 B |
| Image SRAM end (`__image_end`) / room under the RTT reserve (`0x202EBFC0`) | `0x202EB3B4` / 3,084 B | `0x20262280` / 564,544 B |
| Image stored in the slot | — | 1,849,491 B |
| Slot room left | — | 1,034,093 B |

The heap grows by only 8,496 B because the pack's bytes were already heap: before, the heap started at the pack
(`0x202643B0`) and took it over once the boot had inflated it, so the pack's 552,650 B and the constructor list after it
only pushed the image's end up, not the heap's start down. The gain is the SRAM image itself ending lower.

`cargo deluge uf2` fails a build whose image does not fit; the room left is the budget for SDRAM-resident growth
(at about half its size, deflated) and SRAM-resident growth (at its size).

## The UI and immediate mode

The menu is `MenuScene` over constexpr node tables, drawn with the immediate-mode toolkit in `src/ui`: the tables
(118,795 B) are SDRAM data and the scene's code is part of the scenes' 98 KB of SRAM text (see the scenes' section
under [Measured levers](#measured-levers)). The class-per-item menu it replaced is deleted
(`origin/main:src/deluge/gui/menu_item/`, `origin/main:src/deluge/gui/ui/menus.cpp`,
`origin/main:src/deluge/gui/ui/sound_editor.cpp`); deleting it returned 27,808 B of SRAM heap, because the GUI's code
already ran from SDRAM.

The rest of `gui/` gains little from immediate mode:

| Area | Code | Why |
|---|---:|---|
| browser, load, save | ~73 KB | mostly listing and loading logic, which is the same in either paradigm |
| grid views (`instrument_clip_view`, `session_view`, `arranger_view`, `automation_view`, `performance_view`, keyboard) | ~165 KB | large gesture-handling functions |

## Rust

Rust totals 274 KB of code and data. Most of it is subsystems that used to be C (FatFS, storage, USB, sample
streaming), so it is moved function rather than language overhead:

| Subsystem | Size |
|---|---:|
| Filesystem: `embedded_fatfs` (~50 KB, most of it instantiated over the SD block device), the efatfs layer (54 KB, of which 13 KB is `.data` handle tables) and the file channels (`file_bytes`, `file_stream`, `file_directory`, `file_prefix`, ~28 KB) | 139 KB |
| Sample streaming and the resource manager (`deluge_storage_sample_*`, `deluge_storage_stream`, `deluge_storage_resource`, audio loader, streaming loader) | 45 KB, of which 12 KB is the `.data` `REGISTRY` |
| `compiler_builtins`: libm, memcpy, 64-bit division. It serves the C++ app: its `sinf`, `powf`, `expf` and the rest resolve here through 12-byte thunks, and newlib's libm is not linked | 20 KB |
| USB and MIDI | 17 KB |
| Runtime, executor and boot | 15 KB |
| Peripherals, HAL, SD driver | 18 KB |
| `core::fmt`, logging, panic paths | under 7 KB |

Why the filesystem is large: almost none of it is monomorphization, since nearly every `embedded_fatfs` function is
instantiated once. The cost is async state machines. Each `task_*` entry point (`task_dir_open` 3.4 KB, `task_rename`
3.1 KB, `task_unlink` 2.5 KB) and `mount` (9.4 KB) inlines its whole path walk and cluster chain into its own future.
The same shape shows under `embassy_executor`: its 36 KB is our task bodies inlined into `TaskStorage::poll` (the USB
device task 5.5 KB, the audio loader 4.0 KB).

Rust levers:

- `opt-level = "z"`: measured +41.5 KB. Applied with overrides (+31 KB), with no formatting before the MMU is on (see
  [Applied](#applied)).
- Move the shared path-walk and directory-entry helpers out of line (`#[inline(never)]` on non-async helpers, or one
  shared future), so the tasks stop each carrying a copy (*not measured*).
- Make the `.data` tables (`HANDLES`, `TASK_FILES`) zero-initialised or move them to SDRAM, as `REGISTRY` is (see
  [Applied](#applied)).
- `bench_park` is spawned behind a runtime check (`bench_ran`), so non-bench images carry it (1.9 KB plus its task
  pool). A `cfg` gate drops it.

## Applied

On branch `feat/image-size` (with rza1l-hal `40ec4195` on deluge-sdk branch `fix/sram-heap-at-image-end`), everything in
steps 1 and 2 below; the sample-stream `REGISTRY` moved to SDRAM later, with the USB and OLED task pools:

| | Before (`10e2f7133`) | After |
|---|---:|---:|
| SRAM heap | 44 KB | **444 KB** |
| `.text` | 1,701 KB | 1,450 KB |
| `.rodata` | 509 KB | 504 KB |
| `.data` | 41 KB | 27 KB |
| `.bss` | 371 KB | 326 KB |
| `.ARM.extab` + `.ARM.exidx` | 138 KB | 112 KB |
| Boot-only tail (`.sdram_init` load copy, `.init_array`) | 30 KB, stranded mid-image | 43 KB, returned to the heap |

- `--icf=safe`, and `snprintf` resolved to `eyalroz_printf` at link (`build/device.rs`).
- libstdc++'s terminate handler and `__glibcxx_assert_fail` replaced by Rust ones that report through the panic
  handler (`ffi_extra.rs`). A C++ `std::terminate` used to be a silent device death. It now prints over RTT and draws
  the fault pattern on the pads.
- `bench_park` compiled only into `DELUGE_DSP_BENCH` images (`cfg(dsp_bench)`, read from the CMake cache).
- The storage channels' state and the efatfs mount's tables in SDRAM, by v0-mangled module path in
  `linker/sdram_sections.x`. The fragment is passed before rza1-rt's `link.x`, so its patterns win.
- The sample-stream slot table (`deluge_storage_stream`'s `REGISTRY`, 12,296 B of `.data`) and the futures of the
  USB host's supervisor, hub and MIDI device tasks, the USB session task and the OLED render task (their embassy task
  pools, 12,520 B of `.bss`) in SDRAM, by v0-mangled path in `linker/sdram_sections.x`: SRAM heap 106,400 →
  131,248 B on 2026-12-30, measured on the Robin shipping build (`dbt build relwithdebinfo --robin`); the CMake build
  that `dbt test device-image` makes reads 131,440 B. Only a task itself reads or writes its future's state, on the
  thread-mode executor, and the audio and streaming tiers never do; a waker (the USB interrupt, the time driver's
  alarm, another executor) writes only the pool's task header, which is fine in cached SDRAM on this single core, as
  for the storage channels' pools. No DMA reads or writes them: the USB host receives by FIFO reads (rza1-hal's DMA
  receive bounces through its static `RX_BOUNCE`), isochronous audio goes through its static scratch buffers, bulk
  MIDI by FIFO reads, and the OLED through an uncached staging copy. Open, close and the setters reach `REGISTRY` on
  the main and load tiers, and the streaming fill looks a handle up in it once per read, as it does the efatfs
  tables; the render never does. Each moved static sits between its own boundary symbols, ASSERTed at half its
  size, so a rename that stops a pattern matching fails the link. A DSP bench image spawns neither the USB nor the
  OLED task, so its link drops their pools, and `build/device.rs` defines `__sdram_app_tasks_absent` to waive
  their ASSERTs.
  A Rust static's pattern must name its own path; a crate-wide glob such as `*11usb_classes*` also matches generics
  of other crates that the crate instantiated first (v0 appends the instantiating crate), such as
  `log::__private_api::log`, which the boot and the streaming tier call.
- The SDRAM heap starts at `__sdram_static_end`, the end of all static SDRAM content, whatever the section order.
- The setting descriptor and name tables (their rows, extras, conditions and choice words) in SDRAM: every C++
  `menu_tables` inline namespace's `.rodata`, matched in `linker/sdram_sections.x`. A menu or an Edit reads them, never
  the audio tier or an interrupt. They are 15,868 B, measured as +18,976 B of SRAM heap together with the row
  shrinks that followed (heap 306,208 → 325,184 B at `8e794a52b`). The script ASSERTs more than 8 KB of them in
  `.sdram_init`, so a rename that stops the pattern matching fails the link.
- The image ends with the C++ constructor list, which only the boot reads; the SRAM heap starts right after it
  (`__sram_heap_base`).
  rza1l-hal starts the heap at that hook, or at the unrounded image end.
- `-Oz` on the cold C++ (`cmake/optimise_for_size.cmake`, device builds only).
- The logger is installed only after `Board::new` turns the MMU on.
- Rust `opt-level = "z"`, with the sample-streaming crates, the resource manager, both allocators, the HAL and the
  executor at `"s"`: +31 KB, against +42 KB for `"z"` everywhere.

**Nothing may format before the MMU is on.** Built for size, LLVM lowers unaligned reads to `__aeabi_uread4` calls,
and `compiler_builtins` implements that helper as a plain `ldr`. Until the MMU is enabled, all memory is strongly
ordered and an unaligned access faults. `core::fmt` reads its templates unaligned, so the first `"z"` image faulted on
its first log line (DFSR `0x01`). `core` is built by build-std at the root crate's level, so no per-package override
reaches it. With no logger set, the `log` macros return before formatting. The HAL's pre-MMU lines are therefore
dropped, among them `gic::init`'s report of an interrupt a reset left active. The cold C++ under `-Oz` also calls
`__aeabi_uread4`, which is safe only because none of it runs before the MMU is on.

The host test estate passes. The image boots on a device: "going into main loop" at 1.51 s and the job summary at
11.52 s, the same as before. The startup job's worst run was 26 ms, against 21–23 ms for the `"s"` images.

## Placement by library

The layout this moves towards: SRAM holds the platform's buffers, the hot code and its tables, a fixed render budget
and a sample pool; everything else runs or lives in SDRAM.

- **Declared per library.** A `[[placement]]` entry in `scripts/layers.toml` names a library by its path. Path is
  namespace, so `scripts/tasks/placement.py --write` turns the entry into mangled-name patterns in
  `sdram_sections.x`'s marked blocks: code into the SDRAM text range, read-only and initialised data after it,
  zero-initialised data into `.sdram_bss`, each range bounded and size-checked at link (`min_text`, `min_data`,
  `min_bss`). `test_placement` (in `registry-selftest`) fails when the blocks are stale. To place another library, add
  its entry and run the generator.
- **What is placed.** `src/ui`: 214 KB of code, 227 KB of data and 13 KB of statics. Legacy `src/deluge` code is in
  the global namespace and cannot be placed by name; the sources `src/deluge/sdram_sources.txt` lists keep their own
  archive, built without LTO (`libdeluge_app_gui.a`). A force-included `#pragma clang section` was tried and rejected: under ThinLTO it moves
  the prevailing copies of shared header inlines into SDRAM, and 45 hot paths then reached them.
- **The check.** `tools/check_placement.py` runs in the build's staging. It walks direct calls (and lld's long-branch
  thunks) from the boot's code before SDRAM is restarted, the audio and streaming tiers' tasks and every interrupt
  handler, and fails when one reaches SDRAM code. It cannot see an indirect call; for those it reports every SRAM
  vtable with an entry in SDRAM code, against an allowlist of UI-tier classes. Vtables are keyed by their mangled
  `_ZTV` symbol, so two classes with the same readable name keep their own entries, and one walk serves every rule.
  The hot walk also follows the entries of every SRAM vtable whose address a hot function loads, so an object the hot
  path builds keeps its virtuals' callees in SRAM. The playback modes the tick calls through are built elsewhere, so
  the `[hot] dispatch` list names their render virtuals (`considerLaunchEvent`, `doTickForward`,
  `resetPlayPosRendered`, `endPlaybackRendered`): every vtable entry for one of them is a hot root. A virtual call on
  another object handed to the render (clips, outputs) and a call through a function pointer are still invisible: the
  vtable rule checks that such an entry is in SRAM, not what it calls, so SDRAM code behind it is kept off the render
  only by run-time tier guards (`onRenderTier()`, a request the render posts instead of running, an
  `AudioExcludedSection`). A host-only function pointer LTO could fold into a direct call is `volatile` (`g_runner` in
  `playback/move_section.cpp`), so the walk sees no false edge. Findings present when it landed are listed with their
  reasons under `[[known]]` in `tools/placement_roots.toml`, and that list only shrinks: an entry that matches nothing
  fails the build. `--report-hot` prints the size of the code the hot roots reach, by library.
- **The render tiers stay ARM.** The same check fails when a function only the ARM libraries define is linked as
  Thumb. `[isa] arm` in `tools/placement_roots.toml` names them by qualified name (return type and parameters
  dropped): the classic and modern render tiers' namespaces, the synth contracts instantiated over classic's backend,
  the families classic's tier defines under `deluge::synth` or global names, and the standard library instantiated
  over the tier's types. A Thumb library that instantiates one of the tier's inline members (an in-class body of a
  module, a template) emits a weak copy of its own, and the link may keep that copy over the tier's: the render tier
  then runs Thumb code through every call and vtable entry that names it. It reads each function symbol's Thumb bit
  (bit 0 of `st_value`), the bit every branch and vtable entry goes through, and checks every such function rather
  than only those the walk reaches, since a taken-over copy is usually called through a vtable. The fix is to define
  the member out of line in the tier's own unit, so the tier's copy is the only one.
- **A file the render and the interaction tier share is split by tier.** The check walks direct calls only, so a
  function that branches on the tier at run time (`deluge::memory::onRenderTier()`) reaches both tiers' callees as far
  as it can tell; render code calls a render-tier entry point instead (`PlaybackHandler::expectEventRendered`, not
  `expectEvent`). The playback chain the render runs has its render forms (`PlaybackHandler::endPlaybackRendered`,
  `doSongSwapRendered`, `switchToArrangementRendered`, the modes' `resetPlayPosRendered` and `endPlaybackRendered`,
  `Song::endInstancesOfActiveClipsRendered`, `deletePendingOverdubsRendered`,
  `createPendingNextOverdubBelowClipRendered`, `Output::endAnyArrangementRecordingRendered`,
  `endArrangementPlaybackRendered`, `possiblyBeginArrangementRecordingRendered`, the session's section arming): each
  is one template body whose interaction-tier work is compiled out by `if constexpr`. That work is left to the next
  commit (a take's finish, an arrangement end's landing, a made clip's hand-in or a dropped clip's free, all noted as
  recording changes) or asked of the interaction tier by a render request (a song swap's side, a restart of playback
  on a section); a made clip the render cannot note fails (E494) rather than be freed. The render half of a shared
  file goes in a file of its own that stays in SRAM, the rest on `sdram_sources.txt`:
  `model/note/row_publication_render.cpp` (the render's take of a published batch) beside `row_publication.cpp`
  (publishing, run by the interaction tier), 4.9 KB of SRAM between them.
- **What it found first.** The peak index's write side ran from SDRAM although the streaming fill and the recorder's
  card routine call it on their deadlines; it is back in SRAM. Three render paths still ask the legacy UI stack
  whether a screen is open (`getCurrentUI`, `getRootUI`, `samplePreviewUIOpen`): known findings to fix with state the
  render reads.

Measured on the shipping image (both benches off), from `next` `09dabc8e3`:

| | Before | Peak write side to SRAM | `src/ui` placed |
|---|---:|---:|---:|
| SRAM heap | 505,968 B | 501,104 B | **724,384 B** |
| `.text` | 1,481,196 B | 1,486,060 B | 1,278,144 B |
| SDRAM text | 319,146 B | 314,128 B | 521,860 B |
| Room under the RTT reserve | 151,092 B | 148,656 B | 236,624 B |
| SDRAM content (raw → deflated) | 755,676 → 318,512 B | 750,500 → 314,996 B | 974,216 → 470,586 B |

**The cold model code.** The edits (`model/edits/`), most of the project bridge, the legacy writers and favourites run
from SDRAM: no hot root reaches them, by direct call or by a vtable hot code loads. The render does reach some of them
through the playback modes' virtuals (an arrangement's end, a take landing, a song swap), past a tier guard each time:
those paths are not gated. What stays in SRAM of those
directories, and why, is in the comments of `sdram_sources.txt`: the bridge's lane hooks (installed pointers the
check cannot follow), three bridge sources whose header inlines the render calls (`baseline_codec.cpp`,
`param_projection.cpp`, `param_serialization.cpp`), and what a song load's BEGIN step runs (the legacy readers,
`param_build.cpp`, `param_tree.cpp`, `setting_apply.cpp`, `setting_projection.cpp`, `song_serialization.cpp`): from
SDRAM they made BEGIN 38 ms longer. The shipping heap, floor 102,400 B:

| | SRAM heap | Margin |
|---|---:|---:|
| `next` `eb011167fc` | 106,592 B | 4,192 B |
| + the edits | 212,832 B | 110,432 B |
| + the project bridge, the serializers, favourites | 287,792 B | 185,392 B |
| `next` `1ba21a3b49` | 131,536 B | 29,136 B |
| the same moves on `1ba21a3b49`, the load path back in SRAM | 280,656 B | 178,256 B |

The stream bench's second load (Glitchy_2 while Cordae plays), medians of three rounds, `1ba21a3b49` → the moves:
armed 1,250 → 1,260 ms; STAGE 149 → 146, BEGIN 543 → 551, ESSENTIAL 116 → 112, SETTLE 92 → 89 ms; no new
`Audio routine latency high` lines.

## Refactor targets

Audited on 2026-10-11 against `78d32470c`, after everything in [Applied](#applied): the SRAM heap is 444 KB, `.text`
1,505 KB, `.rodata` 433 KB, `.bss` 326 KB. Each target's current cost was measured from the ELF. Savings are estimates
unless marked measured.

| # | Target | Saves | Effort | Risk |
|---:|---|---:|---|---|
| 1 | Oscillator tables to SDRAM | 287 KB | an hour | audio path: bench |
| 2 | Reverb delay lines to SDRAM | 128 KB | an hour | audio path: bench |
| 3 | No exceptions | 100–145 KB | 4–6 days | OOM recovery paths |
| 4 | The class-per-item menu | **done: 27.8 KB of heap** | | |
| 5 | Finish the domain split | 50–70 KB | large | existing program |
| 6 | Inline threshold instead of `-fno-inline-functions` | **done: 241 KB** | | |
| 7 | Container instantiations | 25–30 KB | days | low |
| 8 | Async efatfs | ~25 KB | 3–4 days | low |
| 9 | Diagnostic strings | 15–25 KB | a day | none |
| 10 | Table-driven cold code | 10–12 KB | a day | none |
| 11 | Static destructors | ~6 KB | an hour | none |
| 12 | Streaming statics to SDRAM | ~45 KB | an hour | streaming: bench |

1. **Oscillator tables to SDRAM, 287 KB.** The `dsp::fixed` band-limited tables (74 wave tables, 264 KB, plus
   `kTanhTable`). Link them into `.sdram_init`: SDRAM content costs no SRAM, so the code change is one
   section pattern, and the result stays bit-exact. A voice reads one table of 4–16 KB, sequentially with a stride, so
   each 32-byte line serves about 16 samples. L2 misses then go to SDRAM instead of SRAM. Bench at high polyphony
   across bands.
   - Generating the tables at boot shrinks only the image, not the SRAM. FFTs show that the saw, square and triangle
     tables are exact Fourier truncations of each other, but `analogSquare` and `mysterySynthA/BSaw` are independent
     per band. Rounding a generated saw or square misses the stored values by 1 LSB in 2.7% of samples.
2. **Reverb to SDRAM, 128 KB.** `AudioEngine::reverb` is a `std::variant` sized by its 128 KB members (Mutable,
   Digital; Freeverb is 100 KB). It can go to `.sdram_bss`. Every tap advances sequentially, so it costs about one
   miss per 8 samples per tap (estimate). Bench it. The alternative, heap-allocating only the active model, saves
   just 28 KB.
3. **No exceptions, 100–145 KB.** Today the image carries `.ARM.extab` 34 KB, `.ARM.exidx` 81 KB, about 29 KB of
   landing pads and about 5 KB of unwinder.
   - **Scope:** 16 throw sites (the allocators, the three global `operator new`, `model_out_of_memory`, two copy
     constructors that throw) and 67 catches in 32 files. Because global `new` throws, every std container can throw.
   - **What the catches do:** about 42 convert to an error code, mostly on vector growth. About 12 clean up a
     half-built clone. About 9 ignore the failure. Seven are `catch (...)` firewalls. One is behavioural:
     `sound.cpp` steals a voice when there is no memory for a new one.
   - **Plan:**
     1. `[[noreturn]] oom()` and strong `std::__throw_*` definitions that call it.
     2. Fallible primitives: `try_alloc`, and a small vector with `try_push_back` / `try_reserve` returning
        `std::expected`.
     3. Convert the error-code catches. Make the throwing clones two-phase `cloneFrom() -> Error`.
     4. Allocators and `operator new` call `oom()`.
     5. Build with `-fno-exceptions` and delete the firewalls.
     6. Discard `.ARM.exidx` / `.ARM.extab`. Rust is already `panic=abort`.
4. **The class-per-item menu: done, 27.8 KB.**
   - The menu items, `menus.cpp` and `SoundEditor` are deleted; the menu is `MenuScene` over node tables (see the
     scenes' section under [Measured levers](#measured-levers)). Most of their cost had already moved to SDRAM with the
     GUI's code, so the SRAM heap gained 27,808 B.
   - The context menus (12.4 KB at the audit) are the context-menu scene's descriptor table; their classes are
     deleted.
5. **Finish the domain split, 50–70 KB.**
   - **Measured:** the legacy streaming `read*/write*File` methods are 46.9 KB (209 functions; `Song::readFromFile`
     alone is 5.6 KB). The bridge is 19 KB, and the streaming XML/JSON backends about 9 KB. The new codecs (about
     66 KB) are already linked, so today both paths are paid for.
   - **Interim:** reading everything through `TreeDocument` drops the two streaming deserializers (about 5 KB).
6. **An inline threshold: done, 241 KB.**
   - The app builds with `-finline-functions -mllvm=-inline-threshold=5`, and the ThinLTO link takes
     `-Wl,-mllvm,-inline-threshold=5`; the libraries keep their own flags. Against `-fno-inline-functions`: `.text`
     1,461,568 → 1,302,140 B, `.ARM.exidx` −44 KB, SRAM headroom 72,480 → 313,940 B, calls to functions of 4 bytes or
     less 3,485 → 732.
   - Threshold 0 leaves 297 KB of headroom and 25 leaves 283 KB, at the same speed as 5 within 1%. The link
     threshold is what matters: inlining at the link's default grew SRAM use by 48 KB.
   - Speed, cycles per sample on the rig against `-fno-inline-functions`: the kernels list −21% (geomean), va_shapes
     −8%, fx_chains −2%, filters unchanged (the libraries already inlined).
7. **Container instantiations, 25–30 KB.** De-duplicated (`--icf=safe` already folds some), libstdc++ code is 132 KB.
   `std::vector` is 40.6 KB across 64 element types, 23.6 KB of it growth paths. `_Rb_tree` is 18.3 KB across 14
   instantiations.
   - Constant lookup maps (`map<Button,…>` in `horizontal_menu.cpp` and `patch_cable_strength.cpp`, `set<Scale>` in
     `chord_keyboard.h`) become a switch, array or bitmask: 5.5 KB measured.
   - A `PtrVector<T>` facade over one `vector<void*>`: about 8 KB. On the device, `external_allocator` can alias
     `std::allocator`, since both reach the same heap.
   - A type-erased mutation core for `OrderedPosVector`: 5–6 KB.
   - `MultiRangeArray` without `std::variant`: 3–4 KB.
   - One id-map core for the `Doc*` maps: about 4 KB.
   - `always_inline` on the project allocators: about 2 KB.
   - The audio-tier vectors (`unique_ptr<Voice>`, `VoiceSample*`, `SampleStretcher*`) get fewer calls under the
     facade, but bench them.
8. **Async efatfs, ~25 KB.** Storage and channel code is 110 KB, and generic duplication is not the cause. Each
   await costs about 100–115 B of state-machine boilerplate.
   - `embedded-fatfs` (deluge-sdk's `deluge-embedded-fatfs`) (de)serializes its boot sector, BPB, FSInfo and directory entries one
     awaited field at a time: 15.2 KB. Reading the sector or entry once and parsing it synchronously saves 10–12 KB,
     and makes directory walks faster.
   - Eleven checkout → `with_fs` → commit functions in `efatfs/device.rs` each repeat about 600 B of wrapper. One
     `ctx_op(handle, CtxOp)` path saves 5–6 KB.
   - Path-level operations for `file_bytes` (read/write/stat in one `with_fs`): 4–5 KB.
   - One shared parent walk in `dir.rs` (about 8 copies today): 1.5–2.5 KB.
   - Dropping FAT12: 1.5 KB measured. Check that the host images aren't FAT12.
   - Nine channel REQUEST/RESULT/IN_FLIGHT statics (3.2 KB) sit in SRAM `.data` because their empty state has a
     non-zero niche byte. Zero it, or add the `.data` pattern to `.sdram_init`.
   - Don't make the FS synchronous: a synchronous SD wait on the preemptive streaming executor starves thread mode.
   - Bugs found on the way: `copy_file` reopens the destination for every chunk, and `deluge_efatfs_cluster_size`
     calls `fs.stats()`, which can scan the whole FAT.
9. **Diagnostic strings, 15–25 KB.** About 74 KB of printable strings sit in `.rodata`. The log sites' formats are
   not among them: a site's format lives in `.deluge.sites`, which has no load address.
   - Full `__FILE__` paths and Rust panic locations take 10.5 KB. Use `__FILE_NAME__` (or `-ffile-prefix-map`) and
     `--remap-path-prefix`: 4–8 KB.
10. **Table-driven cold code, 10–12 KB.**
    - `ArpeggiatorBase::calculateRandomizerAmounts` (3.9 KB, one block pasted ten times).
    - `FlashStorage` read/write/reset (5.3 KB).
    - `MidiFollow::initDefaultMappings` (2.5 KB).
    - `chords.cpp`'s 3.8 KB of static initialisation, which could be `constexpr`.
11. **Static destructors, ~6 KB.** 302 `__dtor_` thunks and 305 `atexit` registrations (`-fno-use-cxa-atexit`) for
    globals that are never destroyed. Use `-fno-c++-static-destructors`.
12. **Streaming statics to SDRAM, ~33 KB.** `deluge_storage_sample_source::abi::POOL` (28 KB, opened and closed on
    the audio tier), plus `streaming_fill_task::POOL` and `app_task::POOL` (5.5 KB, which the channel pattern
    misses). Check whether the render path walks them, then bench. The sample-stream `REGISTRY` is in SDRAM
    (see [Applied](#applied)).

Leave in SRAM: `SD_DMA_BUF` (64 KB) and the SSI buffers (24 KB), which are DMA targets on the audio path, and the hot
DSP kernels.

Checked and not worth it: session vs arranger views (little shared code); near-duplicates ICF misses (26 KB over 196
groups, mostly allocator variants); the instrument hierarchy (no parallel duplication); vtables outside the menus
(about 24 KB); collapsing the storage channel tasks into one (about 1 KB, and it loses fairness against the streaming
fill); `std::function` (0.3 KB).

## Suggested order

1. Cheap and contained:
   - `--icf=safe`, the runtime shims and the heap-start fix in rza1-rt's `link_rtt.x`.
   - A `cfg` gate on `bench_park`.
   - The storage-only Rust buffers to SDRAM: the channel task pools and staging buffers (~47 KB) and the efatfs
     `HANDLES` table (10 KB). Only the storage tasks touch them and none are DMA targets. Zero-initialising them alone
     saves nothing, because `.data` and `.bss` are both SRAM.
2. Needs a check with the DSP bench (`tools/dsp_bench.py`):
   - Cold `-Oz` and Rust `opt-level = "z"`.
   - The efatfs path walk out of line: measure it as a variant after `"z"`, which already inlines less.
3. Structural:
   - Remove exceptions (`BAD_ALLOC` → returned errors) and discard `.ARM.exidx`.
   - Cold code to SDRAM.
