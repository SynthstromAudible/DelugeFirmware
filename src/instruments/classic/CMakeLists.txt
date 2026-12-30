include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)

# deluge_instruments_classic_public: the Deluge instrument's public modules, which the host, the UI and the save
# format import: its words (types), its persistent state (state), its params and their saved names (params) and its
# patch vocabulary (patch). Everything else of the instrument is private to it.
add_library(deluge_instruments_classic_public STATIC)
target_sources(deluge_instruments_classic_public PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${CMAKE_CURRENT_LIST_DIR}/types.cppm ${CMAKE_CURRENT_LIST_DIR}/types/lfo_type.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/types/limits.cppm ${CMAKE_CURRENT_LIST_DIR}/types/midi_characteristic.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/types/osc_type.cppm ${CMAKE_CURRENT_LIST_DIR}/types/polyphony_mode.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/types/sample_repeat_mode.cppm ${CMAKE_CURRENT_LIST_DIR}/types/synth_mode.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/state.cppm ${CMAKE_CURRENT_LIST_DIR}/state/source.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/state/engine.cppm ${CMAKE_CURRENT_LIST_DIR}/state/voicing.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/state/envelope.cppm ${CMAKE_CURRENT_LIST_DIR}/state/lfo.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/params.cppm ${CMAKE_CURRENT_LIST_DIR}/patch.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/patch/source.cppm ${CMAKE_CURRENT_LIST_DIR}/patch/cable.cppm)
target_compile_features(deluge_instruments_classic_public PUBLIC cxx_std_23)
target_link_libraries(deluge_instruments_classic_public PUBLIC deluge_plugin_types deluge_base_numeric deluge_dsp_core
                                                                deluge_dsp_fixed deluge_effects)
target_compile_options(deluge_instruments_classic_public PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
deluge_library_warnings(deluge_instruments_classic_public)

# The instrument's render tier, private to it (audio/).
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/audio ${CMAKE_CURRENT_BINARY_DIR}/audio)

# deluge_instruments_classic: the Deluge instrument plugin — its state, its words, its codec and its drawings.
# Built on the plugin API and the effects; its headers import the render tier's modules.
add_library(deluge_instruments_classic STATIC cable_acceptance.cpp codec.cpp schema/sound_node.cpp cable_codec.cpp deluge_synth.cpp mod_matrix.cpp naming.cpp pages.cpp settings.cpp
                                     state_access.cpp state_rules.cpp composed_state.cpp record_edit.cpp route_key.cpp
                                     drawing/classic.cpp drawing/frame_cache.cpp)
target_sources(deluge_instruments_classic PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${CMAKE_CURRENT_LIST_DIR}/drawing.cppm ${CMAKE_CURRENT_LIST_DIR}/drawing/classic.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/drawing/frame_cache.cppm)
target_include_directories(deluge_instruments_classic PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../..)
# src/deluge for the app vocabulary the instrument's legacy includes still reach: the synth headers'
# definitions_cxx.hpp (util/misc.h) and modulation/params/param.h, which the drawing data's param ids come from. It
# leaves with those includes.
target_include_directories(deluge_instruments_classic PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../../deluge)
target_compile_features(deluge_instruments_classic PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_instruments_classic PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                     CXX_EXTENSIONS ON)
endif()
target_link_libraries(deluge_instruments_classic PUBLIC deluge_instruments_classic_public deluge_instruments_classic_audio
                      deluge_plugin deluge_effects deluge_synth_source deluge_synth_voice)
target_compile_options(deluge_instruments_classic PUBLIC ${DELUGE_COMMON_COMPILE_OPTIONS})
deluge_library_warnings(deluge_instruments_classic)
