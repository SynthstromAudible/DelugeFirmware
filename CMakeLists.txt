cmake_minimum_required(VERSION 3.27)
cmake_policy(SET CMP0135 NEW)

# Default to the device toolchain, but let -DCMAKE_TOOLCHAIN_FILE=... win: an unconditional set() here would shadow
# the cache variable the command line creates.
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_LIST_DIR}/scripts/cmake/CMakeToolchainDelugeClang.cmake)
endif()

include(${CMAKE_CURRENT_LIST_DIR}/cmake/deluge_std_manifest.cmake)
project(Deluge
    LANGUAGES CXX C ASM
    VERSION 2.0.0
)
include(FetchContent)
include(ProcessorCount)
include(${CMAKE_CURRENT_LIST_DIR}/cmake/compile_cache.cmake)
ProcessorCount(HOST_NUM_CORES)

# Create our version string
set(RELEASE_TYPE "dev" CACHE STRING "The type of releasepack to build")
set_property(CACHE RELEASE_TYPE PROPERTY STRINGS dev nightly alpha beta rc release)

if(RELEASE_TYPE STREQUAL "release")
    set(SEMVER_PRERELEASE_ID "")
else()
    set(SEMVER_PRERELEASE_ID "-${RELEASE_TYPE}")
endif()

set(Python_ROOT $ENV{DBT_TOOLCHAIN_ROOT}/python CACHE STRING "Path to the Python installation")
find_package(Python REQUIRED COMPONENTS Interpreter)
find_package(Git REQUIRED)

# Get the result of "git rev-parse --short HEAD"
execute_process(
    COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_COMMIT_SHORT
    OUTPUT_STRIP_TRAILING_WHITESPACE
)

# Get the result of "git status --porcelain"
execute_process(
    COMMAND ${GIT_EXECUTABLE} status --porcelain
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_STATUS
    OUTPUT_STRIP_TRAILING_WHITESPACE
)

# Today's date
string(TIMESTAMP DATE_TODAY "%Y.%m.%d")

# Build our version string
if(RELEASE_TYPE STREQUAL "release")
    set(BUILD_VERSION_SUFFIX "-c${PROJECT_VERSION}") # Used for filename
else()
    set(BUILD_VERSION_SUFFIX "-v${PROJECT_VERSION}${SEMVER_PRERELEASE_ID}+${DATE_TODAY}-${GIT_COMMIT_SHORT}") # Used for filename
endif()

string(REPLACE "." "_" BUILD_VERSION_SUFFIX ${BUILD_VERSION_SUFFIX})

option(ENABLE_VERSIONED_OUTPUT "Tag the resulting output files with a semver label" OFF)

if(ENABLE_VERSIONED_OUTPUT)
    set(EXECUTABLE_VERSION_SUFFIX ${BUILD_VERSION_SUFFIX})
else()
    set(EXECUTABLE_VERSION_SUFFIX "")
endif(ENABLE_VERSIONED_OUTPUT)

# Optimization level for the DEBUG config. -Og by default (debuggable). The Rust/Embassy device build
# can raise this to -O2, because it must link DEBUG objects -- Release's slim-LTO objects are
# unreadable to its linker. Whether -Og is actually too slow for real-time audio on hardware is
# UNMEASURED; see the use site for what is and is not known.
set(DELUGE_DEBUG_OPT_LEVEL "-Og" CACHE STRING "Optimization flag for the Debug config (e.g. -Og, -O2)")
# Clang's -Og is its -O1 pipeline, which has no loop vectorizer, yet defines __OPTIMIZE__: a loop's request to vectorize
# (DELUGE_VECTORIZE_FLOAT_LOOP, src/dsp/core/vectorize.h) would fail there as an error (-Wpass-failed under -Werror).
if(DELUGE_DEBUG_OPT_LEVEL MATCHES "^-O[g01]?$")
    add_compile_definitions($<$<CONFIG:DEBUG>:DELUGE_NO_LOOP_VECTORIZER>)
endif()

# Beta/alpha builds compile in extra error-checking (see ALPHA_OR_BETA_VERSION in
# src/definitions.h). Release candidates and final releases turn it off.
if(RELEASE_TYPE STREQUAL "rc" OR RELEASE_TYPE STREQUAL "release")
    add_compile_definitions(ALPHA_OR_BETA_VERSION=0)
endif()

# SYSEX Load option

# MATRIX DRIVER pad logging
option(ENABLE_MATRIX_DEBUG "Enable logging of pad events" OFF)

# Colored output
set(CMAKE_COLOR_DIAGNOSTICS ON)
# COMPILE_LANG_AND_ID, not CXX_COMPILER_ID: the latter queries the CXX compiler
# whatever language is being compiled, so with a clang C++ compiler the flag also
# lands on the ASM command line — which fails if ASM is assembled by GCC.
add_compile_options($<$<COMPILE_LANG_AND_ID:CXX,Clang>:-fansi-escape-codes>)

# __FILE__ (assert and log locations in the loaded image) names repo-relative paths, not the build machine's. The
# macro map leaves DWARF absolute, so debuggers and trace tools still find sources. The in-repo toolchain headers are
# covered by the same prefix; a toolchain outside the repo (DBT_TOOLCHAIN_PATH) gets its own.
add_compile_options(-fmacro-prefix-map=${CMAKE_SOURCE_DIR}/=)
cmake_path(ABSOLUTE_PATH TOOLCHAIN_ROOT NORMALIZE OUTPUT_VARIABLE DELUGE_TOOLCHAIN_ABS_ROOT)
cmake_path(IS_PREFIX CMAKE_SOURCE_DIR "${DELUGE_TOOLCHAIN_ABS_ROOT}" NORMALIZE DELUGE_TOOLCHAIN_IN_REPO)
if(NOT DELUGE_TOOLCHAIN_IN_REPO)
    add_compile_options(-fmacro-prefix-map=${DELUGE_TOOLCHAIN_ABS_ROOT}/=toolchain/)
endif()

# ##### Documentation generation #######
# check if Doxygen is installed
find_package(Doxygen
    OPTIONAL_COMPONENTS dot mscgen dia
)

if(DOXYGEN_FOUND)
    FetchContent_Declare(doxygen-awesome-css
        URL https://github.com/jothepro/doxygen-awesome-css/archive/refs/tags/v2.2.1.tar.gz
        URL_HASH MD5=340d3a206794ac01a91791c2a513991f
    )
    FetchContent_MakeAvailable(doxygen-awesome-css)

    if(NOT ${DOXYGEN_HAVE_DOT})
        message(
            "Can't find GraphViz DOT tool for generating images."
            "Make sure it's on your PATH or install GraphViz")
    endif()

    set(DOXYGEN_PROJECT_NAME "Deluge Firmware")
    string(TIMESTAMP BRIEF "Build date: %Y.%m.%d")
    set(DOXYGEN_PROJECT_BRIEF ${BRIEF})
    set(DOXYGEN_PROJECT_LOGO assets/DelugeLogo.png)
    set(DOXYGEN_HTML_FOOTER assets/DoxygenFooter.html)
    set(DOXYGEN_RECURSIVE YES)
    set(DOXYGEN_EXAMPLE_RECURSIVE YES)

    set(DOXYGEN_NUM_PROC_THREADS ${HOST_NUM_CORES})

    # From doxygen-awesome
    set(DOXYGEN_GENERATE_TREEVIEW YES)
    set(DOXYGEN_DISABLE_INDEX NO)
    set(DOXYGEN_FULL_SIDEBAR NO)
    set(DOXYGEN_HTML_COLORSTYLE LIGHT)
    set(DOXYGEN_HTML_EXTRA_STYLESHEET "${doxygen-awesome-css_SOURCE_DIR}/doxygen-awesome.css")

    set(DOXYGEN_CREATE_SUBDIRS YES)
    set(DOXYGEN_CREATE_SUBDIRS_LEVEL 1) # 32 subdirectories w/~200 files each. 
    set(DOXYGEN_EXTRACT_PRIVATE YES)
    set(DOXYGEN_INTERNAL_DOCS NO)
    set(DOXYGEN_SOURCE_BROWSER NO)
    set(DOXYGEN_QUIET YES)
    set(DOXYGEN_WARNINGS NO)
    set(DOXYGEN_WARN_IF_UNDOCUMENTED NO)
    set(DOXYGEN_WARN_IF_DOC_ERROR NO)
    set(DOXYGEN_WARN_IF_INCOMPLETE_DOC NO)
    set(DOXYGEN_DOT_GRAPH_MAX_NODES 100)
    set(DOXYGEN_GRAPHICAL_HIERARCHY NO)
    set(DOXYGEN_DIRECTORY_GRAPH NO)
    set(DOXYGEN_DOT_CLEANUP NO)

    # README.md files in source directories are
    # revealed in their directory detail page instead
    # of in 'Related Pages'.  Added in doxygen version 1.13. 
    set(DOXYGEN_IMPLICIT_DIR_DOCS YES)

    # set(DOXYGEN_CLANG_ASSISTED_PARSING YES)
    # SET(DOXYGEN_CLANG_DATABASE_PATH build)

    set(DOXYGEN_USE_MDFILE_AS_MAINPAGE ./README.md)

    file(GLOB markdown_SOURCES *.md)

    file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/assets
        DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/html/)

    # 1) Removed 'docs' directory to exclude files 
    # with relative links to GitHub repository
    # leaving doxygen to generate just the API documentation.
    # 2) removed build/src/deluge so completion does not depends on build release
    # Doxygen fails with error after a 'dbt clean' when build/src/deluge is included
    doxygen_add_docs(doxygen ${markdown_SOURCES} src/deluge)
else(DOXYGEN_FOUND)
    message(WARNING
        "Doxygen needs to be installed to generate documentation."
        "Please install from https://github.com/doxygen/doxygen/releases")
endif(DOXYGEN_FOUND)

# Global compilation options
add_compile_options(

    # Feature flags
    -fdiagnostics-parseable-fixits
    -fsigned-char
    -D_GNU_SOURCE # for strcasestr

    # Debug symbols, also for release so we get a full ELF
    $<$<CONFIG:DEBUG,RELEASE,RELWITHDEBINFO>:-ggdb3> # Include

    # Optimization level.
    #
    # DELUGE_DEBUG_OPT_LEVEL sets the Debug config's optimisation level. The default stays -Og so Debug builds
    # remain debuggable; -O2 gives an optimized image without LTO.
    #
    # This comment used to assert that -Og (plus the unconditional -fno-inline-functions below) is "far
    # too slow for real-time audio on the RZ/A1L", citing 15-19 ms routine latencies and continuous voice
    # culling. That claim is RETRACTED as unsupported -- not disproven, but not established either, and it
    # should not be repeated until someone measures it. Both cited symptoms come from wall-clock
    # instruments that a halted core corrupts, and every observation behind them was taken with a debug
    # probe attached:
    #
    #   - The latency figure is `current_time - last_call_time` in deluge_app_render
    #     (audio_engine.cpp) -- ENTRY-TO-ENTRY period, not compute time. Anything that stops the core
    #     between two renders inflates it while the code runs exactly as fast as before.
    #   - Culling keys off `dspTime = getAverageRunTimeForTask(routine_task_id) * 44100`
    #     (AudioEngine::setDireness), the measured elapsed run time of the render task. A probe halt
    #     landing inside a render inflates that too.
    #
    # So the two are not independent confirmations; they are one apparatus reported twice, and neither
    # separates "the code got slower" from "the core stopped". probe-rs is independently suspected of
    # stalling this target (it is why tools/deluge_jlink.py exists), and deluge_app_render's own warning
    # already had to be rate-limited once because unthrottled logging turned the latency figure into a
    # measurement of the logging.
    #
    # To settle it: flash ONE -Og image and run it under tools/deluge_run.py (probe-rs) and then
    # tools/deluge_jlink.py (J-Link), same SD card, comparing the "Audio routine latency high" lines and
    # cull counts. If J-Link reports nominal figures, the slowness was the probe and -Og is usable.
    $<$<CONFIG:DEBUG>:${DELUGE_DEBUG_OPT_LEVEL}>
    $<$<CONFIG:RELEASE,RELWITHDEBINFO>:-O2>

    # GCC-only spellings: clang errors on -fsplit-loops and ignores -funswitch-loops with a
    # warning. The shipping image is the clang one, so these must stay gated.
        $<$<AND:$<CONFIG:RELEASE,RELWITHDEBINFO>,$<CXX_COMPILER_ID:GNU>>:-fsplit-loops>
        $<$<AND:$<CONFIG:RELEASE,RELWITHDEBINFO>,$<CXX_COMPILER_ID:GNU>>:-funswitch-loops>

    # Inlining. Clang inlines the app at a threshold of 5 (scripts/tasks/task-build.py passes the same to the ThinLTO
    # link, where most of the app's inlining happens): calls that cost almost nothing to inline (accessors, std::min,
    # std::clamp, std::array's operator[]) inline, larger functions stay calls unless they are always_inline. The
    # libraries (cmake/deluge_library.cmake) inline at the default threshold instead.
    #
    # Measured against -fno-inline-functions (which clang implements by marking every definition noinline):
    # .text -159 KB and SRAM headroom 72 KB -> 314 KB; on the rig, the kernels list -21% cycles per sample (geomean),
    # va_shapes -8%, fx_chains -2%, filters unchanged. Threshold 25 runs within 1% of it and leaves 31 KB less SRAM;
    # without the threshold, at the default, .text grew 83 KB and SRAM use 48 KB.
    #
    # GCC keeps -fno-inline-functions, which there disables only its -finline-functions pass (verified at -O2:
    # -finline-small-functions, -findirect-inlining, -finline-functions-called-once, -fearly-inlining and
    # -fpartial-inlining all stay enabled).
    $<$<CXX_COMPILER_ID:GNU>:-fno-inline-functions>
    $<$<CXX_COMPILER_ID:Clang>:-finline-functions>
    $<$<AND:$<CXX_COMPILER_ID:Clang>,$<NOT:$<BOOL:$<TARGET_PROPERTY:DELUGE_LIBRARY>>>>:-mllvm=-inline-threshold=5>

    # Link time optimizations
    #
    # Split by compiler. Clang emits ThinLTO bitcode, which the Rust device link
    # (lld) reads directly, so the device build uses real LTO in Release. GCC's
    # slim-LTO objects are for the GCC tree's own compile only; nothing links them. -flto=auto,
    # -fuse-linker-plugin, -flto-partition and -fdevirtualize-at-ltrans are all
    # GCC spellings clang rejects.
    $<$<AND:$<CONFIG:RELEASE,RELWITHDEBINFO>,$<CXX_COMPILER_ID:GNU>>:-flto=auto>
#        $<$<AND:$<CONFIG:RELEASE,RELWITHDEBINFO>,$<CXX_COMPILER_ID:GNU>>:-save-temps=obj>

        $<$<AND:$<CONFIG:RELEASE,RELWITHDEBINFO>,$<CXX_COMPILER_ID:GNU>>:-fuse-linker-plugin>
    # this makes the optimization better at the cost of linking being REALLY slow
        $<$<AND:$<CONFIG:RELEASE,RELWITHDEBINFO>,$<CXX_COMPILER_ID:GNU>>:-flto-partition=none>

        $<$<AND:$<CONFIG:RELEASE,RELWITHDEBINFO>,$<CXX_COMPILER_ID:GNU>>:-fdevirtualize-at-ltrans>

    # COMPILE_LANGUAGE guard: CXX_COMPILER_ID is true whatever language is being
    # compiled, and hand-written assembly has no bitcode to make.
        $<$<AND:$<CONFIG:RELEASE,RELWITHDEBINFO>,$<CXX_COMPILER_ID:Clang>,$<COMPILE_LANGUAGE:C,CXX>>:-flto=thin>
    -ffunction-sections
    -fdata-sections
    # An unwind entry for every function, the nounwind ones (C, noexcept) included: without it they get EXIDX_CANTUNWIND,
    # and a contract violation's backtrace stops at the first of them.
    $<$<COMPILE_LANGUAGE:C,CXX>:-funwind-tables>

    # C++ stuff
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-use-cxa-atexit>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>

    # ASM stuff
    $<$<COMPILE_LANGUAGE:ASM>:-x>
    $<$<COMPILE_LANGUAGE:ASM>:assembler-with-cpp>
)

# Add libraries
add_subdirectory(lib)

# MAINTAINER_MODE, DELUGE_C_STANDARD / DELUGE_CXX_STANDARD and DELUGE_COMMON_COMPILE_OPTIONS.
# Also included by src/platform/host/CMakeLists.txt and tests/trees/host/CMakeLists.txt so the leaf libraries
# (deluge_ui_gfx_*, deluge_ui_*, deluge_base_notify) get the same warning set in all three projects.
include(${CMAKE_CURRENT_LIST_DIR}/cmake/deluge_common_options.cmake)

# DELUGE_CRATE_INCLUDE_DIRS: the Rust crates' C header directories, for the app libraries under src/.
set(DELUGE_REPO_ROOT ${CMAKE_CURRENT_LIST_DIR})
include(${CMAKE_CURRENT_LIST_DIR}/cmake/deluge_crate_includes.cmake)

# Freestanding UndefinedBehaviorSanitizer layer (see src/deluge/io/debug/ubsan_handlers.cpp). Off by default; enable
# with -DDELUGE_UBSAN=ON. We compile with -fsanitize=undefined but do NOT add it to link options - there is no libubsan
# on bare metal, the __ubsan_handle_* hooks are provided in-tree. `alignment` is excluded because the custom allocator
# performs intentional unaligned boundary-tag reads; the vptr check is already off because RTTI is disabled.
#
# Instrumenting the *whole* firmware roughly doubles .text and overflows the internal-RAM region, so UBSAN is scoped to
# a configurable set of source subdirectories (the corruption-prone allocator and container code by default). Point
# DELUGE_UBSAN_SOURCE_DIRS at whichever modules you are hunting in.
option(DELUGE_UBSAN "Enable the freestanding UndefinedBehaviorSanitizer layer" OFF)
set(DELUGE_UBSAN_SOURCE_DIRS "memory;util/container"
    CACHE STRING "Semicolon-separated subdirs under src/deluge to instrument when DELUGE_UBSAN is ON")

# The DSP benchmarks (src/deluge/bench). Off by default; enable with -DDELUGE_DSP_BENCH=ON. A device image built with
# it runs every DSP case once at boot, before the app starts, and prints its BENCH lines over RTT; without it the
# benchmark is not compiled into the app, and its boot hook is empty. src/deluge/CMakeLists.txt applies it.
option(DELUGE_DSP_BENCH "Run the DSP benchmarks at boot (device builds)" OFF)
# Which case list a bench image runs: "kernels" (one case per component), "lanes" (the Linked cases beside their mono
# kernels), "chain" (stages as separate passes beside the same stages as one Chain), "delay" (the whole delay block,
# fused, over real tapes), "filters" (each filter and the filter set, as a voice runs them), "compressor" (fully wet
# and blended, as its owners call it), "mod_fx" (each mod FX type as its owners render it through effects::ModFx) or
# "granular" (the granular kernel with sparse and dense grains, with and without pitch randomness),
# "stutter" (the stutter recording and playing over a native and a resampled tape), "reverb" (each reverb model as the
# engine renders it), "dx7" (a DX7 voice's block in each engine, through the voice adapter), "fm" (the 4-op FM engine's block over each
# mix of its kernel paths), "fx_chains" (each home's effect
# chain runtime beside the same sequence written out over its components), "fft_forward" and "fft_inverse" (the int32
# real FFT at every size the firmware transforms), "mod_matrix" (today's q31 Patcher on the mod-matrix workload),
# "va_shapes" (the virtual-analog shapes as a voice renders them, free-running and hard-synced), "pitch_shift" (the
# sample reader's resampled read and the live pitch shifter), "float_filters" (the float filters in Mono, Poly, Linked
# and Bank), "float_voice" (the float oscillators, envelope and a whole voice in Mono, Poly and Linked),
# "float_warp" (one warped oscillator at 1x and 2x and the half-band decimator), "float_wavetable" (the wavetable
# layout probe: flat and rotated reads per layout and gather form), "float_pool" (the float voice through
# the voice pool at each bank shape and churning), "float_pool_warp" (the warp voice through the voice pool), "physical"
# (the modal bank and the string in their placements, their voicing, and the reciprocal two ways), "resonator" (the
# resonator voice through the pool, String and Modal: the engine's cost tables), "macro" (the Macro
# engine's primitives), "float_pool_stages" (the warp voice per shaper kind and filter/amp path), "layered_drum" (the layered drum's kernels), "analog_drum" (the analog drum kernels and the
# four drums built from them), "sample_lanes" (the shaper's layout breakover, run in batches) or "look_ahead" (each SvfAmp
# voice's Mono bank exact and looking ahead, warm and cold, run in batches).
# The device prints about 70 lines over RTT before it drops some, so the cases come in lists that fit.
set(DELUGE_DSP_BENCH_CASES "kernels" CACHE STRING
    "The DSP bench's case list: kernels, lanes, chain, delay, filters, compressor, mod_fx, granular, stutter, reverb, dx7, fm, fx_chains, fft_forward, fft_inverse, mod_matrix, va_shapes, pitch_shift, float_filters, float_voice, float_warp, float_wavetable, float_pool, float_pool_warp, float_instrument, physical, resonator, macro, float_pool_stages, layered_drum, analog_drum, wfm, sample_lanes, look_ahead, memory or serialization")
set_property(CACHE DELUGE_DSP_BENCH_CASES PROPERTY STRINGS kernels lanes chain delay filters compressor mod_fx granular stutter
                                                           reverb dx7 fm fx_chains fft_forward fft_inverse mod_matrix
                                                           va_shapes pitch_shift float_filters float_voice float_warp float_wavetable float_pool float_pool_warp
                                                           float_instrument physical resonator macro float_pool_stages
                                                           layered_drum analog_drum wfm sample_lanes look_ahead memory
                                                           serialization)

# A bench image's case filters: only the cases whose names contain DELUGE_DSP_BENCH_ONLY (empty: all), less those whose
# names contain an entry of DELUGE_DSP_BENCH_SKIP, a comma-separated list (empty: none); the calibration loop always.
# The rest are not built, so a list too large for one image runs as two.
set(DELUGE_DSP_BENCH_ONLY "" CACHE STRING "Build only the bench cases whose names contain this")
set(DELUGE_DSP_BENCH_SKIP "" CACHE STRING "Skip the bench cases whose names contain any entry of this comma-separated list")

# The streaming benchmark (src/deluge/bench/stream_bench.h). Off by default; enable with -DDELUGE_STREAM_BENCH=ON. A device
# image built with it loads the first song after boot, plays it, loads the second while playing, and prints where each
# streaming chunk's service time went over RTT; tools/stream_bench.py runs it. Paths are as on the card.
option(DELUGE_STREAM_BENCH "Run the streaming benchmark after boot (device builds)" OFF)
set(DELUGE_STREAM_BENCH_SONG_A "SONGS/SONG001.XML" CACHE STRING "The streaming benchmark's first song, played on its own")
set(DELUGE_STREAM_BENCH_SONG_B "SONGS/SONG002.XML" CACHE STRING "The streaming benchmark's second song, loaded while the first plays")

# The float wavetable load check (src/deluge/bench/wavetable_load_bench.h). Off by default. A device image built with it
# writes a wavetable WAV under DELUGE/WTCACHE after boot, loads it as each float kind twice (built, then from the card
# cache), prints WT-LOAD lines over RTT, and deletes its files; `deluge_jlink.py --until WT-LOAD-DONE` collects them.
option(DELUGE_WAVETABLE_LOAD_BENCH "Run the float wavetable load check after boot (device builds)" OFF)

# GCC static analyzer (-fanalyzer). Off by default; enable with -DDELUGE_ANALYZER=ON. This is a compile-time (not
# runtime) pass: it walks each function's paths looking for leaks, use-after-free, double-free, mismatched alloc/dealloc
# and similar. Thanks to the [[gnu::malloc(delugeDealloc, 1)]] annotation on delugeAlloc it follows ownership through
# the Deluge allocator, not just libc malloc/free. It does NOT change codegen, so the resulting binary is unaffected.
#
# -fanalyzer is slow and, on C++, prone to false positives, so it is scoped to a configurable set of subdirs (same idea
# as DELUGE_UBSAN) and is NOT wired into -Werror. Read its warnings as leads to investigate, not hard failures. Point
# DELUGE_ANALYZER_SOURCE_DIRS at whichever modules you are auditing.
option(DELUGE_ANALYZER "Run GCC's -fanalyzer over selected source dirs" OFF)
set(DELUGE_ANALYZER_SOURCE_DIRS "memory;util/container"
    CACHE STRING "Semicolon-separated subdirs under src/deluge to analyze when DELUGE_ANALYZER is ON")

# The device image's platform implements libdeluge/trace.h; deluge_base_log carries no host sink there.
set(DELUGE_LOG_HOST_SINK OFF CACHE BOOL "" FORCE)
# The device image's call sites write their records into .deluge.sites (deluge-events-emit's deluge_events_sites.x).
set(DELUGE_SITE_RECORDS device CACHE STRING "" FORCE)

# Deluge sources
add_subdirectory(src)

# The static archives the device link takes (build/link_closure/app/<config>.txt), which
# src/platform/device/build/device.rs links and scripts/tasks/task-build.py builds.
include(${CMAKE_CURRENT_LIST_DIR}/cmake/deluge_link_closure.cmake)
deluge_link_closure(app ROOTS deluge_app deluge_platform_mem deluge_storage_sample_convert_cc)

# DELUGE_UBSAN / DELUGE_ANALYZER apply their target-scoped properties here, after add_subdirectory(src) has
# created deluge_app (src/deluge/CMakeLists.txt) -- target_compile_definitions() and set_source_files_properties()
# TARGET_DIRECTORY both require the target to already exist.
if(DELUGE_UBSAN)
    target_compile_definitions(deluge_app PUBLIC DELUGE_UBSAN=1)
    foreach(_ubsan_dir ${DELUGE_UBSAN_SOURCE_DIRS})
        file(GLOB_RECURSE _ubsan_srcs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/deluge/${_ubsan_dir}/*.cpp)
        if(_ubsan_srcs)
            set_source_files_properties(${_ubsan_srcs} TARGET_DIRECTORY deluge_app
                PROPERTIES COMPILE_OPTIONS "-fsanitize=undefined;-fno-sanitize=alignment")
        endif()
    endforeach()
endif()

if(DELUGE_ANALYZER)
    foreach(_an_dir ${DELUGE_ANALYZER_SOURCE_DIRS})
        file(GLOB_RECURSE _an_srcs CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/deluge/${_an_dir}/*.cpp)
        if(_an_srcs)
            set_source_files_properties(${_an_srcs} TARGET_DIRECTORY deluge_app
                PROPERTIES COMPILE_OPTIONS "-fanalyzer")
        endif()
    endforeach()
endif()
