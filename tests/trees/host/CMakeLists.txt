# Gate unit:
#     every test directory under tests/unit that names the host tree (tests/support/cmake/specs.cmake): the CppSpec
#     drivers and the model-equality driver on the committed songs; the DSP library specs and the synth library's link
#     closure (tests/unit/dsp); and the gfx-layer and layer-rules checks, on the host: policies,
#     parsers, storage state machines, the UI's pure steps, DSP kernels against scalar references.
#     Pass extra ctest arguments after --, e.g. `dbt test unit -- -R stitch_spec`
#
# Gate param-mapping-sweep:
#     every one of the 2^32 stored words converts to the same knob position and menu number through each plugin
#     mapping kind as through the reference arithmetic kept verbatim in tests/unit/plugin/param_mapping_reference.h,
#     under UBSan; the unit-tier param_mapping spec covers the knob and menu positions exhaustively and a spread of
#     words, this covers every word. Its ctest is labelled nightly, which the unit gate leaves out.

cmake_minimum_required(VERSION 3.24)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deluge_std_manifest.cmake)
project(DelugeTests)
# scripts/check_includes.py judges the host build from this tree's compile database.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/compile_cache.cmake)

# MAINTAINER_MODE, DELUGE_C_STANDARD / DELUGE_CXX_STANDARD and DELUGE_COMMON_COMPILE_OPTIONS,
# also included by the device (top-level CMakeLists.txt) and host-sim (src/platform/host/CMakeLists.txt)
# projects. The UI libraries libs.cmake adds (src/ui's and src/base/notify) apply
# DELUGE_COMMON_COMPILE_OPTIONS themselves, so their warning set is identical wherever they build.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deluge_common_options.cmake)

enable_testing()

find_package(Python3 COMPONENTS Interpreter)
if (Python3_Interpreter_FOUND)
    add_test(NAME layers
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/../../../scripts/check_layers.py)
    add_test(NAME layer_rules
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/../../../scripts/check_layer_rules.py)
endif ()

# ETL (etl::string): the app's text builders take etl::istring (functions.h's note-length names among them), so the
# spec drivers reach it.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deps.cmake)
FetchContent_MakeAvailable(etl)
link_libraries(etl::etl)

add_compile_options(-Wno-unknown-warning-option)
# Optimised as far as debugging allows, with full debug information: the specs run fast enough and still step cleanly.
add_compile_options(-Og -ggdb3)

set(DELUGE_TEST_TREE host)
# Every compile checks the standard library's preconditions (span and container bounds among them), so a read past an
# end fails the spec rather than going unseen at the tree's optimisation level. Tree-wide, not per target: the std
# module is built once for the tree, and libstdc++'s inline code differs under the macro.
add_compile_definitions(_GLIBCXX_ASSERTIONS)
include(${CMAKE_CURRENT_LIST_DIR}/../../support/cmake/specs.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../support/cmake/libs.cmake)

# The C++ the Cargo tests link (their build.rs, DELUGE_CPP_TREE): the sample-convert shim the sample crates call and
# what it reaches, as link_closure/sample_convert/<config>.txt.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deluge_link_closure.cmake)
deluge_link_closure(sample_convert ROOTS deluge_storage_sample_convert_cc)
# The region-fill differential's C++ reference slice, its Cargo test's region_fill closure.
add_subdirectory(${DELUGE_REPO_ROOT}/tests/component/differential/region_fill_differential
                 ${CMAKE_BINARY_DIR}/region_fill_differential EXCLUDE_FROM_ALL)
deluge_link_closure(region_fill ROOTS region_fill_differential_cc)

# dsp-diff's host half: the portable DSP primitives' outputs, which its gate compares with the ARM tree's.
add_subdirectory(${DELUGE_REPO_ROOT}/tests/component/dsp-diff ${CMAKE_BINARY_DIR}/dsp-diff-build)
# The log round trip's host half (its gate builds and runs it).
add_subdirectory(${DELUGE_REPO_ROOT}/tests/component/log-round-trip ${CMAKE_BINARY_DIR}/log-round-trip-build)

# The allocator, resource and sample crates, members of the root Cargo workspace.
set(RUST_ALLOC ${CMAKE_CURRENT_LIST_DIR}/../../../src/base/alloc)
set(RUST_RESOURCE ${CMAKE_CURRENT_LIST_DIR}/../../../src/storage/resource)
set(RUST_SAMPLE_FILL ${CMAKE_CURRENT_LIST_DIR}/../../../src/storage/sample/fill)
set(RUST_SAMPLE_READER ${CMAKE_CURRENT_LIST_DIR}/../../../src/storage/sample/reader)
set(RUST_SAMPLE_PEAKS ${CMAKE_CURRENT_LIST_DIR}/../../../src/storage/sample/peaks)
set(RUST_SAMPLE_SOURCE ${CMAKE_CURRENT_LIST_DIR}/../../../src/storage/sample/source)
set(RUST_STREAM ${CMAKE_CURRENT_LIST_DIR}/../../../src/storage/stream)
set(RUST_CONVERT ${CMAKE_CURRENT_LIST_DIR}/../../../src/storage/sample/convert)
set(RUST_TEST_RUST ${CMAKE_CURRENT_LIST_DIR}/rust)

if (UNIX)
    # The deluge_test_rust umbrella staticlib, built ONCE for the host's own target and shared across the specs that
    # link it (it re-exports the allocator and resource-manager C ABIs, and deluge_spec needs it: audio_file_format.cpp's
    # header parse is its Rust decoder). Defining the build here keeps two subdirectories from emitting colliding rules
    # for the same output. Built from the root workspace with its host-test profile (opt 3, LTO, panic=abort: the C++
    # binaries abort on panic), into this tree's own target dir.
    set(RUST_WS ${CMAKE_CURRENT_LIST_DIR}/../../..)
    set(RUST_LIB ${RUST_WS}/target/tests-host/host-test/libdeluge_test_rust.a)
    file(GLOB_RECURSE RUST_SOURCES CONFIGURE_DEPENDS
        ${RUST_ALLOC}/src/*.rs ${RUST_RESOURCE}/src/*.rs ${RUST_TEST_RUST}/src/*.rs)
    add_custom_command(
        OUTPUT ${RUST_LIB}
        # The target dir is named, as RUST_LIB is: `dbt test` sets CARGO_TARGET_DIR for its own cargo builds, and a
        # build that followed it would leave RUST_LIB as it was, so the specs would link a stale decoder.
        COMMAND cargo build -p deluge_test_rust --profile host-test --target-dir ${RUST_WS}/target/tests-host
        WORKING_DIRECTORY ${RUST_WS}
        DEPENDS ${RUST_SOURCES}
            ${RUST_WS}/Cargo.lock
            ${RUST_WS}/Cargo.toml ${RUST_ALLOC}/Cargo.toml
            ${RUST_RESOURCE}/Cargo.toml ${RUST_TEST_RUST}/Cargo.toml
        COMMENT "Building Rust deluge_test_rust staticlib (host)"
        VERBATIM)
    add_custom_target(deluge_rust_rs_build DEPENDS ${RUST_LIB})
    add_library(deluge_rust_rs STATIC IMPORTED GLOBAL)
    set_target_properties(deluge_rust_rs PROPERTIES IMPORTED_LOCATION ${RUST_LIB})
    add_dependencies(deluge_rust_rs deluge_rust_rs_build)
    # The event renderer deluge_base_log's host sink calls: the umbrella carries it.
    add_library(deluge_events_c INTERFACE)
    target_link_libraries(deluge_events_c INTERFACE deluge_rust_rs pthread dl m)

    # A second umbrella build, with `sample_abi` on, for the sample_reader spec: the sample
    # crates export their C ABI on a host build only with their `c_abi` feature, which
    # `sample_abi` turns on. Its own --target-dir keeps the two feature sets' outputs apart.
    set(RUST_LIB_SIM ${RUST_WS}/target/tests-host-sim/host-test/libdeluge_test_rust.a)
    # Own glob (not layered on RUST_SOURCES -- GLOB_RECURSE patterns are wildcards, not a list of
    # already-resolved paths to re-glob), mirroring src/platform/host/CMakeLists.txt's own SIM_RUST_SOURCES.
    file(GLOB_RECURSE RUST_SOURCES_SIM CONFIGURE_DEPENDS
        ${RUST_ALLOC}/src/*.rs ${RUST_RESOURCE}/src/*.rs
        ${RUST_SAMPLE_READER}/src/*.rs ${RUST_SAMPLE_PEAKS}/src/*.rs ${RUST_SAMPLE_FILL}/src/*.rs
        ${RUST_SAMPLE_SOURCE}/src/*.rs ${RUST_STREAM}/src/*.rs ${RUST_CONVERT}/src/*.rs ${RUST_CONVERT}/build.rs
        ${RUST_TEST_RUST}/src/*.rs)
    add_custom_command(
        OUTPUT ${RUST_LIB_SIM}
        COMMAND cargo build -p deluge_test_rust --profile host-test --features sample_abi
            --target-dir ${RUST_WS}/target/tests-host-sim
        WORKING_DIRECTORY ${RUST_WS}
        DEPENDS ${RUST_SOURCES_SIM}
            ${RUST_WS}/Cargo.lock
            ${RUST_WS}/Cargo.toml ${RUST_ALLOC}/Cargo.toml
            ${RUST_RESOURCE}/Cargo.toml ${RUST_TEST_RUST}/Cargo.toml
            ${RUST_SAMPLE_READER}/Cargo.toml ${RUST_SAMPLE_PEAKS}/Cargo.toml ${RUST_SAMPLE_FILL}/Cargo.toml
            ${RUST_SAMPLE_SOURCE}/Cargo.toml ${RUST_STREAM}/Cargo.toml ${RUST_CONVERT}/Cargo.toml
        COMMENT "Building Rust deluge_test_rust staticlib with the sim feature (host)"
        VERBATIM)
    add_custom_target(deluge_rust_rs_sim_build DEPENDS ${RUST_LIB_SIM})
    add_library(deluge_rust_rs_sim STATIC IMPORTED GLOBAL)
    set_target_properties(deluge_rust_rs_sim PROPERTIES IMPORTED_LOCATION ${RUST_LIB_SIM})
    add_dependencies(deluge_rust_rs_sim deluge_rust_rs_sim_build)
else ()
    # The app's specs link the umbrella staticlib (audio_file_format.cpp's header parse is its Rust decoder), built
    # above for Linux and macOS only.
    message(FATAL_ERROR "the host tree needs the deluge_test_rust staticlib (deluge_rust_rs), "
                        "built here for Linux and macOS only")
endif ()

# deluge_spec: the app code the host specs exercise outside the app's own libraries, built once and linked by every
# directory whose specs test the app or the UI (app_specs, gfx_specs, ui_widgets_specs, shell_specs, notify_specs,
# scenes_specs, midi_specs, base_specs, harness_specs, io_debug_specs).
set(_src ${DELUGE_REPO_ROOT}/src)
set(_tests ${DELUGE_REPO_ROOT}/tests)
add_library(deluge_spec STATIC
  # The audio-file header parser and its dependency-free byte and format helpers (the file-loading regression net).
  ${_src}/deluge/storage/audio/audio_file_format.cpp
  ${_src}/deluge/storage/build_value.cpp
  ${_src}/deluge/storage/value_tree_deserializer.cpp
  ${_src}/deluge/util/audio_format_helpers.cpp
  ${_src}/deluge/util/lookuptables/lookuptables.cpp
  ${_tests}/support/mocks/printf_sink.cpp
  ${_tests}/support/mocks/mock_firmware_version.cpp
  # ObjectPool guards its free list with CriticalSectionGuard, whose C ABI the BSP owns; the specs have no BSP, and
  # single-threaded drivers have nothing to mask.
  ${_tests}/support/mocks/mock_critical_section.cpp
  # The pad-grid crash pattern, against fault_pattern_spec.cpp's recording board.
  ${_src}/deluge/io/debug/fault_pattern.cpp
  # The UI layers' code under test that is not in their own libraries: the guest and its host against fakes
  # of the ports they call, the hid button decode, the menu node ids and validator (model-free) against fake
  # shortcuts and bindings, and the level-0 and level-3 harness writers and tables.
  ${_src}/deluge/ports/notify_drain_mapping.cpp
  ${_tests}/unit/app/guest/support/fake_control_surface.cpp
  ${_src}/app/guest.cpp
  ${_src}/app/ui_host.cpp
  ${_tests}/unit/app/guest/support/fake_device_registry.cpp
  ${_tests}/unit/app/guest/support/fake_guest_ports.cpp
  ${_src}/ui/scenes/menu/node_id.cpp
  ${_src}/ui/scenes/menu/validate.cpp
  ${_tests}/unit/ui/scenes/menu/support/fake_shortcuts.cpp
  ${_tests}/unit/ui/scenes/menu/support/fake_bindings_relevant.cpp
  ${_tests}/harness/ui_script.cpp
  ${_tests}/harness/snapshot.cpp
  ${_tests}/harness/level3/host_script_tables.c
  ${_tests}/harness/level3/host_snapshot.c
)
# deluge_ui_widgets_oled: the starfield and rainfall animations the specs and previews drive. deluge_rust_rs: the
# umbrella staticlib above, because audio_file_format.cpp's header parse is its Rust decoder (deluge-sdk's
# deluge-audio-format, reached through include/libdeluge/audio_format.h). deluge_music: the
# project headers import the module deluge.music. deluge_base_log: fault_pattern.cpp logs on the fault channel.
# deluge_ui_l10n: the specs and the UI import deluge.ui.l10n for their text. deluge_dsp_fp: the audio
# engine's and the sample recorder's headers import deluge.dsp.fp.dynamics. deluge_synth_voice: the audio engine's and the
# sound's headers import deluge.synth.voice. deluge_instruments_classic_public: definitions_cxx.hpp imports the
# instrument's words. deluge_note_devices_arp: the param sets' and the players' headers import
# deluge.note_devices.arp.params. deluge_instruments_classic_audio: the instrument's sound state imports its engine
# table. deluge_ui_views_*: the scenes' headers import the views they draw. deluge_project: the project
# headers the guest's ports reach import deluge.project.row_order and deluge.project.clip_places.
target_link_libraries(deluge_spec PUBLIC
  eyalroz_printf deluge_dsp_vector deluge_dsp_drivers deluge_dsp_fixed deluge_dsp_fp deluge_midi deluge_serialization
  deluge_ui_widgets_oled deluge_ui_gfx_oled deluge_ui_gfx_grid deluge_ui_widgets_core deluge_ui_widgets_grid
  deluge_ui_shell deluge_base_notify deluge_rust_rs deluge_music deluge_base_log deluge_base_numeric
  deluge_base_containers deluge_base_concurrency deluge_base_text deluge_ui_l10n deluge_synth_voice
  deluge_note_devices_arp deluge_instruments_classic_public deluge_instruments_classic_audio deluge_ui_views_waveform
  deluge_ui_views_grid deluge_ui_views_oled deluge_project)
target_include_directories(deluge_spec PUBLIC ${_src}/deluge ${_src} ${_tests}/support/mocks
                                                  ${DELUGE_REPO_ROOT}/include)
# The paths its sources read and write (support/test_paths.h).
deluge_test_paths(deluge_spec)
# tests/ for "harness/..." and "support/golden_update.h".
target_include_directories(deluge_spec PRIVATE ${_tests})

# Every test directory under tests/unit that names this tree (tests/support/cmake/specs.cmake).
deluge_spec_directories(${DELUGE_REPO_ROOT}/tests/unit)
