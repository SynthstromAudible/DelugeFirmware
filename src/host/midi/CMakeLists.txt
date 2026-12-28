# deluge_host_midi: the host's MIDI runtime. deluge.host.midi.control: what a received control does, the dispatcher
# that decides which of learn, MPE expression, global commands, song mappings, MIDI follow, song knobs and the outputs
# hear a message, in what order, and who claims it. On the MIDI library's message, the project's target types and
# base's function_ref; scripts/check_layers.py (its library in scripts/layers.toml) holds it to that.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)

add_library(deluge_host_midi STATIC ${CMAKE_CURRENT_LIST_DIR}/control.cpp)
target_sources(deluge_host_midi PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${CMAKE_CURRENT_LIST_DIR}/control.cppm)
target_include_directories(deluge_host_midi PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../..)
target_compile_features(deluge_host_midi PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_host_midi PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                    CXX_EXTENSIONS ON)
endif()
target_link_libraries(deluge_host_midi PUBLIC deluge_midi deluge_project deluge_base)
target_compile_options(deluge_host_midi PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
deluge_library_warnings(deluge_host_midi)
