# deluge_commands: the undo history's API. deluge.commands.history: a write's transaction becomes a step, undo and redo
# restore one; deluge.commands.run: a run of writes that is one step; deluge.commands.steps: what names a step, and the
# step store the history runs over. On the project's transactions; scripts/check_layers.py (its library in
# scripts/layers.toml) holds it to that.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)

add_library(deluge_commands STATIC ${CMAKE_CURRENT_LIST_DIR}/history.cpp)
target_sources(deluge_commands PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${CMAKE_CURRENT_LIST_DIR}/steps.cppm ${CMAKE_CURRENT_LIST_DIR}/run.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/history.cppm)
target_include_directories(deluge_commands PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_features(deluge_commands PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_commands PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                   CXX_EXTENSIONS ON)
endif()
target_link_libraries(deluge_commands PUBLIC deluge_project deluge_base)
target_compile_options(deluge_commands PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
deluge_library_warnings(deluge_commands)
