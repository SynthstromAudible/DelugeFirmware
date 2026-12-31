# Add the sources to the target
file(GLOB_RECURSE deluge_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_LIST_DIR}/*.S
  ${CMAKE_CURRENT_LIST_DIR}/*.c
  ${CMAKE_CURRENT_LIST_DIR}/*.cpp
  # The application object and its composition (src/app): the shell's host, built with the app.
  ${CMAKE_CURRENT_LIST_DIR}/../app/*.cpp
)

# The DSP benchmark (bench/) is in the app only on a device build with DELUGE_DSP_BENCH. Its boot hook,
# app_bench.cpp, is always in, and is empty without the option. The host trees build the runner and the cases for
# their spec only (tests/unit/deluge/bench); the PMU counters program CP15, which only the device has.
list(FILTER deluge_SOURCES EXCLUDE REGEX .*/bench/.*)
list(APPEND deluge_SOURCES ${CMAKE_CURRENT_LIST_DIR}/bench/app_bench.cpp)
# The streaming benchmark (bench/stream_bench.h) runs only on a device build with DELUGE_STREAM_BENCH. Every device
# build compiles its driver, an SDRAM source, as the Robin build does; it is code only with DELUGE_STREAM_BENCH.
set(_stream_bench_on FALSE)
if(NOT DELUGE_HOST)
  list(APPEND deluge_SOURCES ${CMAKE_CURRENT_LIST_DIR}/bench/stream_bench.cpp)
  if(DELUGE_STREAM_BENCH)
    set(_stream_bench_on TRUE)
  endif()
endif()
# The float wavetable load check (bench/wavetable_load_bench.h): a device build with DELUGE_WAVETABLE_LOAD_BENCH.
set(_wavetable_load_bench_on FALSE)
if(DELUGE_WAVETABLE_LOAD_BENCH AND NOT DELUGE_HOST)
  set(_wavetable_load_bench_on TRUE)
  list(APPEND deluge_SOURCES ${CMAKE_CURRENT_LIST_DIR}/bench/wavetable_load_bench.cpp)
endif()
set(_dsp_bench_on FALSE)
if(DELUGE_DSP_BENCH AND NOT DELUGE_HOST)
  set(_dsp_bench_on TRUE)
  list(APPEND deluge_SOURCES
    ${CMAKE_CURRENT_LIST_DIR}/bench/runner.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/mod_fx_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/granular_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/stutter_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/pitch_shift_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/stretch_voice_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/float_filter_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/float_voice_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/float_warp_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/float_wavetable_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/float_pool_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/float_instrument_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/physical_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/macro_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/memory_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/memory_check.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/serialization_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/runtime_check.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/layered_drum_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/analog_drum_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/analog_drum_voicing.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/layered_drum_voicing.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/reverb_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/dx7_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/fm_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/wfm_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/fft_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/mod_matrix_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/note_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/plays_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/publish_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/record_pair_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/topology_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/slot_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/envelope_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/va_shape_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/chain_cases.cpp
    ${CMAKE_CURRENT_LIST_DIR}/bench/pmu_a9.cpp
  )
  # The mod FX cases call effects::ModFx::render, which deluge_effects builds; mod_fx_cases.cpp keeps the app's flags.
  # The reverb cases call the engine's reverb; reverb_cases.cpp keeps the app's flags.
endif()

# ---------------------------------------------------------------------------
# deluge_app: the PORTABLE application. It links only the portable libraries and
# the <libdeluge/...> boundary headers — no HAL and no BSP. The boundary's
# deluge_* functions are undefined symbols here, resolved when the Rust BSP links
# the app (src/platform/device/build/, on the device and on the host).
# scripts/check_layers.py's platform-boundary rule keeps HAL and BSP includes out of the app.
# ---------------------------------------------------------------------------
# An OBJECT library (not STATIC): its object files embed directly into whichever
# executable links it. That keeps the app objects always-present, so the mutual
# references between the app and the BSP (the
# boundary) resolve without static-archive scan-order games.
add_library(deluge_app OBJECT
  ${deluge_SOURCES}
)

# The UI, input, file and project-edit code, and stem export, are built for size: none runs per sample.
# Excluded: storage's sample streaming, cluster cache and multisample ranges, which voices read while they
# play.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/optimise_for_size.cmake)
set(_deluge_cold_sources ${deluge_SOURCES})
list(FILTER _deluge_cold_sources INCLUDE REGEX
  "/src/deluge/(storage|io/debug|model/(project_bridge|edits|action|consequence|favourite)|processing/stem_export)/")
list(FILTER _deluge_cold_sources EXCLUDE REGEX "/src/deluge/storage/(audio|cluster|multi_range)/")

# The sources that run from SDRAM (sdram_sources.txt): built for size, and on the device without LTO.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/sdram_sources.txt)
file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/sdram_sources.txt _deluge_sdram_entries)
set(_deluge_sdram_sources)
list(TRANSFORM _deluge_sdram_entries STRIP)
list(FILTER _deluge_sdram_entries EXCLUDE REGEX "^(#|$)")
foreach(_src IN LISTS deluge_SOURCES)
  cmake_path(RELATIVE_PATH _src BASE_DIRECTORY ${CMAKE_CURRENT_LIST_DIR} OUTPUT_VARIABLE _rel)
  foreach(_entry IN LISTS _deluge_sdram_entries)
    string(FIND "${_rel}" "${_entry}" _at)
    if((_entry MATCHES "/$" AND _at EQUAL 0) OR _rel STREQUAL _entry)
      list(APPEND _deluge_sdram_sources ${_src})
      break()
    endif()
  endforeach()
endforeach()

list(APPEND _deluge_cold_sources ${_deluge_sdram_sources})
list(REMOVE_DUPLICATES _deluge_cold_sources)
deluge_optimise_sources_for_size(${_deluge_cold_sources})

# The device runs the SDRAM sources from SDRAM. The BSP archives their objects apart (libdeluge_app_gui.a)
# and its linker fragment places their code by that archive, so they must reach the link as native
# objects: under ThinLTO lld would see only its own anonymous backend outputs.
if(NOT DELUGE_HOST)
  set_property(SOURCE ${_deluge_sdram_sources} APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
  # malloc and its family, out of LTO: the code generator may make calls to them after LTO has run (malloc and memset
  # fused into calloc, say), so their definitions must be ordinary objects, as src/platform/mem's are.
  set_property(SOURCE ${CMAKE_CURRENT_LIST_DIR}/memory/c_allocator.cpp APPEND PROPERTY COMPILE_OPTIONS -fno-lto)
endif()

target_include_directories(deluge_app PUBLIC
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_LIST_DIR}
    ${SHARED_INCLUDE}
    ${CMAKE_SOURCE_DIR}/include # <libdeluge/...> boundary headers
    ${DELUGE_CRATE_INCLUDE_DIRS} # the Rust crates' C headers (cmake/deluge_crate_includes.cmake)
)

target_link_libraries(deluge_app PUBLIC
    eyalroz_printf
    deluge_dsp # the clean L0 library primitives migrate into (synth untangling Phase 1)
    deluge_instruments_classic_audio # the Deluge instrument's render tier: sources, engines, voice and modulation
    argon_module # Argon, imported as the module argon
    etl::etl
    deluge_base
    deluge_midi
    deluge_project   # the project model (deluge::project::Song)
    deluge_commands  # the history's API (deluge::commands::History)
    deluge_host_midi # the host's MIDI runtime: the dispatcher (deluge.host.midi.control)
    deluge_ui_controls # the gold knobs' focus
    deluge_plugin_types # the host–plugin contract's data-only types
    deluge_plugin # the host–plugin contract's interface
    deluge_instruments_classic_public # the Deluge instrument's public modules (definitions_cxx.hpp imports its words)
    deluge_instruments_classic # the Deluge instrument's state, words and codec
    deluge_instruments_modern # the modern instrument behind the CLAP boundary
    deluge_effects # the effects' words, state and codec
    deluge_host_chains # the host chain's param table and pages
    deluge_host_params # the rows of the runtime's param collections, by kind and index
    deluge_host_memory # the host's memory service: render-tier reservations and block pools
    deluge_note_devices_arp # the arpeggiator's params (deluge.note_devices.arp.params)
    deluge_serialization # the document tree and its XML and JSON parsers
    deluge_music # note sets, scales, keys and scale mapping
    deluge_ui_views_waveform # a waveform view's columns, peaks and navigation
    deluge_ui_gfx_oled # pure drawing primitives
    deluge_ui_gfx_grid
    deluge_ui_widgets_core # the immediate-mode UI toolkit
    deluge_ui_widgets_oled
    deluge_ui_widgets_grid
    deluge_ui_shell # surfaces, scene stack, input lowering, services, tick, flush
    deluge_base_notify # the model->UI notification channel
    deluge_base_log # log sites (deluge.base.log)
    deluge_base_profile # spans, counters and stats (deluge.base.profile)
    deluge_base_numeric # bits, division, limits, fixed point
    deluge_base_containers # FixedVector, SegmentedVector
    deluge_base_concurrency # the render's publication, retirement and event lane
    deluge_base_text # numbers as text
    deluge_storage_files # the browser's name order
)
# The UI layers above the app that its entry points and legacy views call into: linked, not compiled against (their
# headers come through SHARED_INCLUDE), so the app's own compiles take nothing from them. The link closure
# (cmake/deluge_link_closure.cmake) reaches them, and the scenes' own links, through here.
target_link_libraries(deluge_app PRIVATE $<LINK_ONLY:deluge_ui_scenes> $<LINK_ONLY:deluge_ui_views_grid>)

target_compile_definitions(deluge_app PUBLIC
    $<$<CONFIG:DEBUG,RELWITHDEBINFO>:IN_HARDWARE_DEBUG=1>
)

# The share of a block period the render may spend before a new voice steals the lowest-priority one
# (processing/engines/voice_budget.h), in percent. Here rather than at the top level, so the host builds get it too.
set(DELUGE_VOICE_BUDGET_PERCENT "85" CACHE STRING "The share of a block period the render may spend before a new voice steals one, in percent")
target_compile_definitions(deluge_app PRIVATE DELUGE_VOICE_BUDGET_PERCENT=${DELUGE_VOICE_BUDGET_PERCENT})

target_compile_options(deluge_app PUBLIC ${DELUGE_COMMON_COMPILE_OPTIONS})

if(_dsp_bench_on)
    message(STATUS "DSP benchmarks run at boot (DELUGE_DSP_BENCH)")
    target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH=1)
    # The delay, the filters and the compressor ship from deluge_dsp_fixed, so their cases build as that library does
    # (dsp/CMakeLists.txt): ARM mode, -finline-functions at LLVM's default threshold in place of the app's 5, and no
    # LTO. They are a target of their own because a source cannot change mode alone: it imports std, and clang loads a
    # module only into a compile for the module's own mode (cmake/deluge_library.cmake).
    add_library(deluge_bench_dsp_fixed_cases STATIC
      ${CMAKE_CURRENT_LIST_DIR}/bench/delay_feedback_cases.cpp
      ${CMAKE_CURRENT_LIST_DIR}/bench/delay_cases.cpp
      ${CMAKE_CURRENT_LIST_DIR}/bench/filter_cases.cpp
      ${CMAKE_CURRENT_LIST_DIR}/bench/compressor_cases.cpp
    )
    # The app's language and flags, then the DSP library's; DELUGE_LIBRARY keeps the app's inline threshold off them.
    set_target_properties(deluge_bench_dsp_fixed_cases PROPERTIES
      CXX_STANDARD ${DELUGE_CXX_STANDARD}
      CXX_STANDARD_REQUIRED ON
      CXX_EXTENSIONS ON
      DELUGE_LIBRARY TRUE
    )
    target_compile_options(deluge_bench_dsp_fixed_cases PRIVATE
      ${DELUGE_COMMON_COMPILE_OPTIONS} -fno-lto -finline-functions -marm)
    target_compile_definitions(deluge_bench_dsp_fixed_cases PRIVATE DELUGE_DSP_BENCH=1
      $<$<CONFIG:DEBUG,RELWITHDEBINFO>:IN_HARDWARE_DEBUG=1>)
    # The app's include roots and the libraries the cases render, as the bench spec builds them
    # (tests/unit/deluge/bench); linking deluge_app itself would make a cycle with an OBJECT library.
    target_include_directories(deluge_bench_dsp_fixed_cases PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${CMAKE_CURRENT_LIST_DIR}/..)
    target_link_libraries(deluge_bench_dsp_fixed_cases PRIVATE deluge_dsp deluge_instruments_classic_audio deluge_base argon
                          deluge_instruments_modern_audio)
    target_link_libraries(deluge_app PUBLIC deluge_bench_dsp_fixed_cases)
    if(DELUGE_DSP_BENCH_CASES STREQUAL "lanes")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_LANES=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "chain")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_CHAIN=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "delay")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_DELAY=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "filters")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FILTERS=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "compressor")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_COMPRESSOR=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "mod_fx")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_MOD_FX=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "granular")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_GRANULAR=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "stutter")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_STUTTER=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "reverb")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_REVERB=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "dx7")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_DX7=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "fm")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FM=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "fx_chains")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FX_CHAINS=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "fft_forward")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FFT_FORWARD=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "fft_inverse")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FFT_INVERSE=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "mod_matrix")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_MOD_MATRIX=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "profile")
        # No cases: what a log frame, a span and a stat add cost (app_bench.cpp). Build at DELUGE_LOG_FLOOR=trace.
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_PROFILE=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "va_shapes")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_VA_SHAPES=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "pitch_shift")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_PITCH_SHIFT=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "float_filters")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FLOAT_FILTERS=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "float_voice")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FLOAT_VOICE=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "float_warp")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FLOAT_WARP=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "float_wavetable")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FLOAT_WAVETABLE=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "float_pool")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FLOAT_POOL=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "float_pool_warp")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FLOAT_POOL_WARP=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "float_instrument")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FLOAT_INSTRUMENT=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "physical")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_PHYSICAL=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "resonator")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_RESONATOR=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "macro")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_MACRO=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "float_pool_stages")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_FLOAT_POOL_STAGES=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "sample_lanes")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_SAMPLE_LANES=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "look_ahead")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_LOOK_AHEAD=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "layered_drum")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_LAYERED_DRUM=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "analog_drum")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_ANALOG_DRUM=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "wfm")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_WFM=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "memory")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_MEMORY=1)
    elseif(DELUGE_DSP_BENCH_CASES STREQUAL "serialization")
        target_compile_definitions(deluge_app PRIVATE DELUGE_DSP_BENCH_SERIALIZATION=1)
    elseif(NOT DELUGE_DSP_BENCH_CASES STREQUAL "kernels")
        message(FATAL_ERROR "DELUGE_DSP_BENCH_CASES is kernels, lanes, chain, delay, filters, compressor, mod_fx, granular, stutter, \
reverb, dx7, fm, fx_chains, fft_forward, fft_inverse, mod_matrix, va_shapes, pitch_shift, float_filters, float_voice, float_warp, float_pool, float_pool_warp, float_instrument, physical, resonator, macro, float_pool_stages, layered_drum, analog_drum, wfm, sample_lanes, memory or serialization, \
not '${DELUGE_DSP_BENCH_CASES}'")
    endif()
    message(STATUS "DSP bench case list: ${DELUGE_DSP_BENCH_CASES}")
    # The runtime self-check (bench/runtime_check.h), printed before the cases.
    if(DELUGE_RUNTIME_CHECK)
        target_compile_definitions(deluge_app PRIVATE DELUGE_RUNTIME_CHECK=1)
        message(STATUS "Runtime self-check: on")
    endif()
    # The Wavetable FM probe's chunk length (WfmStage::kChunk), for an image that times another
    if(DEFINED DELUGE_WFM_CHUNK AND NOT DELUGE_WFM_CHUNK STREQUAL "")
        target_compile_definitions(deluge_app PRIVATE DELUGE_WFM_CHUNK=${DELUGE_WFM_CHUNK})
        message(STATUS "Wavetable FM chunk: ${DELUGE_WFM_CHUNK}")
    endif()
    if(NOT DELUGE_DSP_BENCH_ONLY STREQUAL "")
        target_compile_definitions(deluge_app PRIVATE "DELUGE_DSP_BENCH_ONLY=\"${DELUGE_DSP_BENCH_ONLY}\"")
        message(STATUS "DSP bench cases containing: ${DELUGE_DSP_BENCH_ONLY}")
    endif()
    if(NOT DELUGE_DSP_BENCH_SKIP STREQUAL "")
        target_compile_definitions(deluge_app PRIVATE "DELUGE_DSP_BENCH_SKIP=\"${DELUGE_DSP_BENCH_SKIP}\"")
        message(STATUS "DSP bench cases skipping: ${DELUGE_DSP_BENCH_SKIP}")
    endif()
endif()

if(_stream_bench_on)
    message(STATUS "Streaming benchmark runs after boot (DELUGE_STREAM_BENCH): ${DELUGE_STREAM_BENCH_SONG_A}, then ${DELUGE_STREAM_BENCH_SONG_B}")
    target_compile_definitions(deluge_app PRIVATE DELUGE_STREAM_BENCH=1
        DELUGE_STREAM_BENCH_SONG_A="${DELUGE_STREAM_BENCH_SONG_A}"
        DELUGE_STREAM_BENCH_SONG_B="${DELUGE_STREAM_BENCH_SONG_B}")
endif()
if(_wavetable_load_bench_on)
    message(STATUS "Float wavetable load check runs after boot (DELUGE_WAVETABLE_LOAD_BENCH)")
    target_compile_definitions(deluge_app PRIVATE DELUGE_WAVETABLE_LOAD_BENCH=1)
endif()

if(ENABLE_MATRIX_DEBUG)
    message(STATUS "Extra pad matrix debug enabled")
    target_compile_definitions(deluge_app PUBLIC ENABLE_MATRIX_DEBUG=1)
endif(ENABLE_MATRIX_DEBUG)

# NB: deluge_app deliberately references no executable — it is a self-contained,
# platform-agnostic app library that the Rust BSP links, on the device (from
# src/CMakeLists.txt's tree) and on the host (from src/platform/host/CMakeLists.txt's).

