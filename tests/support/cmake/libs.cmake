# The src/ libraries the spec directories link, each added once per tree before any spec directory: a directory only
# links, so no directory depends on another having been added first. Every one is EXCLUDE_FROM_ALL, so a tree builds
# only the libraries something in it links.
#
# A tree's root include()s this after specs.cmake (deluge_test_neon) and after its compile options, which the libraries
# are built with. It sets SHARED_INCLUDE, DELUGE_HOST, DELUGE_TEST_UNSAFE_MATH_OPTIONS, DELUGE_TEST_FMA_OPTIONS and
# deluge_test_library_variant in the root's scope, where the libraries and the spec directories read them, so it is
# include()d, never add_subdirectory()d.
include_guard(GLOBAL)

set(_deluge_src ${DELUGE_REPO_ROOT}/src)
set(_deluge_libs ${CMAKE_BINARY_DIR}/libs)
# The include root the src/ libraries name each other's headers from.
cmake_path(SET SHARED_INCLUDE ${_deluge_src})
# Vendored headers (<gsl/gsl>) come from third_party/, as system includes.
include_directories(SYSTEM ${DELUGE_REPO_ROOT}/third_party)
# The CLAP headers (<clap/...>): the instrument boundary's ABI.
include_directories(SYSTEM ${DELUGE_REPO_ROOT}/third_party/clap)
# The firmware's standard and warning set (DELUGE_CXX_STANDARD, DELUGE_COMMON_COMPILE_OPTIONS), read by every library
# below as the device build reads them, so each builds here at the standard and with the warnings it ships with. A root
# that has already included them (the host tree) keeps its own.
if(NOT DEFINED DELUGE_CXX_STANDARD)
  include(${DELUGE_REPO_ROOT}/cmake/deluge_common_options.cmake)
endif()

# The standalone engine libraries, which the host and the ARM tree both test: serialization, music, the plugin
# contract and its types, the effects, the host chains' table, the classic instrument, the project model, the
# history's API and the host's waveform cache; the controls and the waveform view are added here only off the host
# tree, which gets them through src/ui. Each is built with only the standalone libraries' include roots, so a hidden dependency on the app
# fails the tree's build.
add_subdirectory(${_deluge_src}/serialization ${_deluge_libs}/serialization EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/music ${_deluge_libs}/music EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/plugin/types ${_deluge_libs}/plugin-types EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/plugin ${_deluge_libs}/plugin EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/effects ${_deluge_libs}/effects EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/note_devices/arp ${_deluge_libs}/note-devices-arp EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/host/chains ${_deluge_libs}/host-chains EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/host/params ${_deluge_libs}/host-params EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/host/memory ${_deluge_libs}/host-memory EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/instruments/classic ${_deluge_libs}/instruments-classic EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/project ${_deluge_libs}/project EXCLUDE_FROM_ALL)
add_subdirectory(${_deluge_src}/commands ${_deluge_libs}/commands EXCLUDE_FROM_ALL)
# The host tree gets the controls, the waveform view, gfx and the widgets through src/ui below. Off it, gfx and the
# widgets are here for definitions_cxx.hpp, which imports deluge.ui.gfx.oled.metrics and deluge.ui.widgets.core.metrics,
# so a spec of app code links deluge_ui_gfx_oled and deluge_ui_widgets_core.
if(NOT DELUGE_TEST_TREE STREQUAL "host")
  add_subdirectory(${_deluge_src}/ui/gfx ${_deluge_libs}/ui-gfx EXCLUDE_FROM_ALL)
  add_subdirectory(${_deluge_src}/ui/widgets ${_deluge_libs}/ui-widgets EXCLUDE_FROM_ALL)
  add_subdirectory(${_deluge_src}/ui/controls ${_deluge_libs}/ui-controls EXCLUDE_FROM_ALL)
  add_subdirectory(${_deluge_src}/ui/views/waveform ${_deluge_libs}/ui-views-waveform EXCLUDE_FROM_ALL)
endif()

if(DELUGE_TEST_TREE STREQUAL "host")
  # The host tree's own: printf and MIDI for the app's specs; the scenes' binding to the model; the UI libraries
  # under src/ui (the strings, gfx, widgets, controls, shell, the waveform view), which include from SHARED_INCLUDE;
  # and the level-3 UI script runner (tests/harness/level3).
  add_subdirectory(${DELUGE_REPO_ROOT}/third_party/printf ${_deluge_libs}/printf EXCLUDE_FROM_ALL)
  add_subdirectory(${_deluge_src}/midi ${_deluge_libs}/midi EXCLUDE_FROM_ALL)
  add_subdirectory(${_deluge_src}/host/midi ${_deluge_libs}/host-midi EXCLUDE_FROM_ALL)
  add_subdirectory(${_deluge_src}/ui/scenes/bind ${_deluge_libs}/ui-scenes-bind EXCLUDE_FROM_ALL)
  add_subdirectory(${_deluge_src}/ui ${_deluge_libs}/ui EXCLUDE_FROM_ALL)
  # The compressor's menu page and the knob push reach argon through effects/.
  deluge_test_neon(deluge_ui_scenes)
  add_subdirectory(${DELUGE_REPO_ROOT}/tests/harness/level3 ${_deluge_libs}/level3 EXCLUDE_FROM_ALL)
endif()

# The DSP library (deluge_dsp_fixed, deluge_dsp_fp) and the synth contracts, built as the firmware builds them,
# and what they reach outside themselves. Spec directories link them; none compiles their sources. A host tree off Linux
# builds only the triangle distribution spec of the dsp specs (tests/unit/dsp), which links none of them.
#
# Off the A9 they build as the host sim builds them: DELUGE_HOST leaves out the library flags' ARM mode and the DX7's
# NEON kernel. The ARM tree builds them as the device does, the DX7's modern operators through
# fixed/dx7/neon_fm_kernel.s.
if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  set(DELUGE_HOST ON)
endif()
FetchContent_MakeAvailable(etl)
# The specs reach every log level.
set(DELUGE_LOG_FLOOR trace CACHE STRING "" FORCE)
add_subdirectory(${DELUGE_REPO_ROOT}/src/base ${CMAKE_BINARY_DIR}/libs/base EXCLUDE_FROM_ALL)
add_subdirectory(${DELUGE_REPO_ROOT}/src/dsp ${CMAKE_BINARY_DIR}/libs/dsp EXCLUDE_FROM_ALL)
add_subdirectory(${DELUGE_REPO_ROOT}/src/synth ${CMAKE_BINARY_DIR}/libs/synth EXCLUDE_FROM_ALL)
# The modern instrument: its render tier, its state and its glue.
add_subdirectory(${DELUGE_REPO_ROOT}/src/instruments/modern ${CMAKE_BINARY_DIR}/libs/instruments-modern EXCLUDE_FROM_ALL)
add_subdirectory(${DELUGE_REPO_ROOT}/src/plugin/resources ${CMAKE_BINARY_DIR}/libs/plugin-resources EXCLUDE_FROM_ALL)
# What the browser, the loaders and the savers share about the card's files (the browser's name order).
add_subdirectory(${DELUGE_REPO_ROOT}/src/storage/files ${CMAKE_BINARY_DIR}/libs/storage-files EXCLUDE_FROM_ALL)

# The app's sample conversion and stitching kernels, for the specs that call them outside the app library and for the
# sample-convert shim (src/storage/sample/convert), which the Cargo tests of the crates that reach it link from here.
add_library(deluge_storage_audio_stream_kernels STATIC EXCLUDE_FROM_ALL
  ${_deluge_src}/deluge/storage/audio/stream/convert.cpp
  ${_deluge_src}/deluge/storage/audio/stream/stitch.cpp
  ${_deluge_src}/deluge/util/audio_format_helpers.cpp)
target_include_directories(deluge_storage_audio_stream_kernels PUBLIC
  ${DELUGE_REPO_ROOT}/include ${_deluge_src} ${_deluge_src}/deluge ${DELUGE_CRATE_INCLUDE_DIRS})
# definitions_cxx.hpp, which the kernels' headers include, imports deluge.ui.gfx.oled.metrics,
# deluge.ui.widgets.core.metrics and deluge.instruments.classic.types; the kernels import deluge.dsp.vector.
target_link_libraries(deluge_storage_audio_stream_kernels PUBLIC deluge_ui_gfx_oled deluge_ui_widgets_core
                      deluge_instruments_classic_public deluge_dsp_vector)
set_target_properties(deluge_storage_audio_stream_kernels PROPERTIES
  CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
add_subdirectory(${_deluge_src}/storage/sample/convert ${_deluge_libs}/storage-sample-convert EXCLUDE_FROM_ALL)
foreach(library deluge_storage_audio_stream_kernels deluge_storage_sample_convert_cc)
  deluge_test_neon(${library})
endforeach()

# The app's code the DSP library reaches outside itself: the lookup tables and the noise stream. On the device these are
# app objects; here they are one archive, so a driver pulls in only what its code reaches. The noise stream is the fixed
# backend's generator, so the archive links that library for its module.
add_library(deluge_test_dsp_closure STATIC EXCLUDE_FROM_ALL
  ${DELUGE_REPO_ROOT}/src/deluge/util/lookuptables/lookuptables.cpp
  ${DELUGE_REPO_ROOT}/src/deluge/util/synth_noise.cpp)
target_include_directories(deluge_test_dsp_closure PRIVATE
  ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/src ${DELUGE_REPO_ROOT}/tests/support/mocks)
set_target_properties(deluge_test_dsp_closure PROPERTIES
  CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
target_link_libraries(deluge_test_dsp_closure PRIVATE deluge_dsp_fixed)

# Each library names the archives it reaches, link-only, so every link line puts them after it. Classic's render tier
# reaches the effects' saturation.
target_link_libraries(deluge_dsp_fp PRIVATE $<LINK_ONLY:deluge_test_dsp_closure>)
target_link_libraries(deluge_instruments_classic_audio PRIVATE $<LINK_ONLY:deluge_effects> $<LINK_ONLY:deluge_test_dsp_closure>)
target_link_libraries(deluge_instruments_modern PRIVATE $<LINK_ONLY:deluge_test_dsp_closure>)

# The dsp libraries, classic's render tier, the effects and their closures each get argon's backend (deluge_test_neon):
# the effects' sidechain reaches argon through the vector module and the drivers, which a host without NEON reaches
# through SIMDe.
foreach(library deluge_dsp_vector deluge_dsp_drivers deluge_dsp_fixed deluge_dsp_fp deluge_instruments_classic_audio
                deluge_instruments_modern deluge_effects deluge_test_dsp_closure)
  deluge_test_neon(${library})
endforeach()

# deluge_test_library_variant(<library> <suffix> OPTIONS <option>...)
#
# <library>_<suffix>: <library> built again from its own sources, with its own properties and usage requirements, plus
# OPTIONS. A spec driver that holds code to other compile flags links the variant, so the library code it reaches is
# built under those flags too. A module library's interfaces are its own alone: the variant links the library for them.
function(deluge_test_library_variant library suffix)
  cmake_parse_arguments(PARSE_ARGV 2 arg "" "" "OPTIONS")
  set(variant ${library}_${suffix})
  get_target_property(sources ${library} SOURCES)
  get_target_property(source_dir ${library} SOURCE_DIR)
  list(TRANSFORM sources PREPEND ${source_dir}/ REGEX "^[^/$]")
  # A module has one home: the variant compiles the library's other sources (its implementation units among them)
  # under its options, and takes the interfaces from the library itself.
  list(FILTER sources EXCLUDE REGEX "\\.cppm$")
  add_library(${variant} STATIC EXCLUDE_FROM_ALL ${sources})
  foreach(property COMPILE_DEFINITIONS COMPILE_OPTIONS COMPILE_FEATURES INCLUDE_DIRECTORIES LINK_LIBRARIES
                   INTERFACE_COMPILE_DEFINITIONS INTERFACE_COMPILE_OPTIONS INTERFACE_INCLUDE_DIRECTORIES
                   INTERFACE_LINK_LIBRARIES C_STANDARD C_STANDARD_REQUIRED CXX_STANDARD CXX_STANDARD_REQUIRED
                   CXX_EXTENSIONS UNITY_BUILD CXX_SCAN_FOR_MODULES)
    get_target_property(value ${library} ${property})
    if(NOT value STREQUAL "value-NOTFOUND")
      set_property(TARGET ${variant} PROPERTY ${property} ${value})
    endif()
  endforeach()
  get_target_property(module_sets ${library} CXX_MODULE_SETS)
  if(module_sets)
    target_link_libraries(${variant} PUBLIC ${library})
  endif()
  target_compile_options(${variant} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:${arg_OPTIONS}>")
endfunction()

# The flag sets specs are held to beside the tree's own: unsafe-math float flags (divide.h's specs), and the fused
# multiply-add an FMA target runs (x86 only: the A9 has none and an arm64 host rejects -mfma), which the float library's
# variant is built with.
set(DELUGE_TEST_UNSAFE_MATH_OPTIONS -O2 -funsafe-math-optimizations)
set(DELUGE_TEST_FMA_OPTIONS -mfma)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i[3-6]86")
  deluge_test_library_variant(deluge_dsp_fp fma OPTIONS ${DELUGE_TEST_FMA_OPTIONS})
endif()
