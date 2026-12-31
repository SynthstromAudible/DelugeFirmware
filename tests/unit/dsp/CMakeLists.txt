# The DSP library and synth specs built with the tree's own flags: on the x86 host (NEON through SIMDe), on the A9 under
# qemu (its own NEON) and on the host under UBSan, so every assertion that holds on both architectures is also an
# x86-against-NEON check of a vector kernel. The specs held to other flags build beside them, one driver per
# directory: fused/ (an FMA target's -mfma) and arm/ (the A9's own assembly).
# README.md says how to add one.
if(DELUGE_TEST_TREE STREQUAL "host" AND NOT (UNIX AND NOT APPLE))
  # The specs assume the Linux host tree's NEON, SIMDe's portable path, which the golden captures were made against. The triangle distribution
  # spec (dsp/core's header alone) assumes nothing of it, so a host tree off Linux builds that one by itself.
  deluge_specs_driver(dsp_specs ONLY_HOST triangle_distribution_spec.cpp
    INCLUDES ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/src)
  return()
endif()
include(${CMAKE_CURRENT_LIST_DIR}/dsp_specs.cmake)

# The libraries as the tree builds them (tests/support/cmake/libs.cmake); the effects link-only, so their warning set
# stays theirs. SOURCES: the frozen reference patcher and the rules model the matrix specs compare against, and the metronome whose menu volume click_spec computes. The triangle
# distribution spec (dsp/core's header alone) is the host tree's only, as are the character checks against Mutable
# Instruments' code (the reference_* specs): they render seconds of audio through both and scan their spectra, which
# qemu would take minutes over.
deluge_specs_driver(dsp_specs TREES host arm ubsan NEON
  ONLY_HOST triangle_distribution_spec.cpp reference_mi_drums_spec.cpp reference_mi_macro_spec.cpp
            mi_physical_reference_spec.cpp analog_drums_reference_spec.cpp classic_modulation_bench_spec.cpp
  SOURCES reference_patcher.cpp matrix_rules_model.cpp
          ${DELUGE_REPO_ROOT}/src/deluge/bench/analog_drum_voicing.cpp
          ${DELUGE_REPO_ROOT}/src/deluge/bench/layered_drum_voicing.cpp
          ${DELUGE_REPO_ROOT}/src/deluge/processing/metronome/metronome.cpp
          ${DELUGE_DSP_SPEC_ASM}
  # deluge_ui_gfx_oled, deluge_instruments_classic_public: the references include definitions_cxx.hpp, which imports
  # deluge.ui.gfx.oled.font and deluge.instruments.classic.types.
  LIBRARIES deluge_instruments_classic_audio $<LINK_ONLY:deluge_effects> deluge_dsp_fixed deluge_dsp_fp deluge_test_dsp_closure
            deluge_ui_gfx_oled deluge_instruments_classic_public etl::etl deluge_host_memory
  INCLUDES ${DELUGE_DSP_SPEC_INCLUDES}
  DEFINITIONS ${DELUGE_DSP_SPEC_DEFINITIONS})
if(TARGET dsp_specs)
  deluge_dsp_spec_flags(dsp_specs)
endif()

# Standalone-link proof for classic's render-tier core (x86 only: the closure is arch-agnostic). Its TUs and only their
# gui-free dependency TUs link into an executable with nothing from the app; a successful link (no undefined symbols,
# no gui/model/processing/storage objects) proves the core is self-contained. This is the link-time companion to
# scripts/check_layers.py's transitive classic-audio-boundary rule. The source set is the `nm -u` closure of the core's
# objects: param-math (param_functions), the numeric LUTs, interpolation, the noise stream (synth_noise), the routing
# compile (patch_routing) and the matrix (compiler, evaluator). It is listed by hand, not linked from the libraries:
# the list is what the proof states. The fixed backend is linked for its modules' interfaces, which the listed sources
# import.
if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  add_executable(synth_link_test
    ${CMAKE_CURRENT_LIST_DIR}/synth_link_main.cpp
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/matrix/compiler.cpp
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/matrix/evaluator.cpp
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/modulation/envelope.cpp
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/modulation/lfo.cpp
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/matrix/param_functions.cpp
    ${DELUGE_REPO_ROOT}/src/dsp/fixed/interpolation/table_interpolation.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/util/synth_noise.cpp
    ${DELUGE_REPO_ROOT}/src/deluge/util/lookuptables/lookuptables.cpp
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/modulation/patch_routing.cpp
  )
  target_link_libraries(synth_link_test PRIVATE etl::etl deluge_dsp_vector deluge_dsp_drivers deluge_dsp_fixed
                                              deluge_instruments_classic_public)
  target_sources(synth_link_test PRIVATE FILE_SET CXX_MODULES BASE_DIRS ${DELUGE_REPO_ROOT}/src FILES
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/modulation.cppm
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/modulation/envelope.cppm
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/modulation/lfo.cppm
    ${DELUGE_REPO_ROOT}/src/instruments/classic/audio/modulation/lfo_sync.cppm)
  deluge_test_neon(synth_link_test)
  target_include_directories(synth_link_test PRIVATE
    ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/src ${DELUGE_REPO_ROOT}/include)
  target_link_options(synth_link_test PRIVATE -Wl,--no-undefined)
  add_test(NAME synth_link_test COMMAND synth_link_test)
endif()
