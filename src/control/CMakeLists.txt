# deluge_control — what a control does: the dispatcher that decides which of learn, MPE expression, global commands,
# song mappings, MIDI follow, song knobs and the outputs hear a received MIDI message, in what order, and who claims it.
# Pure: it reaches the MIDI library's message, the project's target types and base's function_ref, and
# scripts/check_layers.py (its library in scripts/layers.toml) holds it to that.
file(GLOB_RECURSE deluge_control_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cpp)

add_library(deluge_control STATIC ${deluge_control_SOURCES})
# Headers are included as "control/..."; the include root is src/ (this directory's parent).
target_include_directories(deluge_control PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_features(deluge_control PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_control PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                  CXX_EXTENSIONS ON)
endif()
target_link_libraries(deluge_control PUBLIC deluge_midi deluge_project deluge_base)
target_compile_options(deluge_control PUBLIC ${DELUGE_COMMON_COMPILE_OPTIONS})

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_control)
