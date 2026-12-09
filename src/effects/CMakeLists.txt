# deluge_effects: the effects' words, their settings as plain state, the codec of an owner element's effect
# entries, and the host chains' effect components. Built on the plugin API and the L0 DSP library (`src/dsp`); serves the
# Deluge instrument's per-sound effects and the host chains.
add_library(deluge_effects STATIC chain.cpp chain_core.cpp track_chain.cpp master_chain.cpp fx_section.cpp codec.cpp bitcrush.cpp compressor.cpp delay.cpp delay_arena.cpp filter.cpp granular.cpp mod_fx.cpp reverb.cpp saturation.cpp stutter.cpp send_and_volume.cpp settings.cpp setting_params.cpp sidechain.cpp slot_chain.cpp kinds/kinds.cpp)
# src/deluge stays on the path for the app headers the DSP library's headers reach (util/, definitions_cxx.hpp); the
# library boundary check limits which.
target_include_directories(deluge_effects PUBLIC ${CMAKE_CURRENT_LIST_DIR}/.. ${CMAKE_CURRENT_LIST_DIR}/../deluge)
target_compile_features(deluge_effects PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_effects PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                  CXX_EXTENSIONS ON)
endif()
target_link_libraries(deluge_effects PUBLIC deluge_plugin)
# argon, header-only, as the DSP library links it: the sidechain's public header holds a Control of the duck envelope, and the
# kernel core it reaches includes the NEON vector wrappers. A tree without real NEON gets SIMDe through each consumer:
# tests/support/cmake/specs.cmake's deluge_test_neon() adds it PRIVATE to the target it is called on, so this library
# does not pass it on.
target_link_libraries(deluge_effects PUBLIC argon)
# The filter, the compressor and the sidechain run the DSP library's compiled filter set, compressor and duck envelope
# (deluge_dsp_fixed), which every tree that builds this library builds: the device, the host sim and the spec trees.
# Link-only: the DSP library's compile definitions stay out of this library.
target_link_libraries(deluge_effects PRIVATE $<LINK_ONLY:deluge_dsp_fixed>)
# The resonator kinds voice through the float DSP library's compiled tables (dsp/float/physical/voicing.cpp).
target_link_libraries(deluge_effects PRIVATE $<LINK_ONLY:deluge_dsp_float>)
target_compile_options(deluge_effects PUBLIC ${DELUGE_COMMON_COMPILE_OPTIONS})
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_effects)
