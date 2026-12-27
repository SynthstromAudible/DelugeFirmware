# The modern instrument. deluge_instruments_modern_state: its public state, which its render tier (audio/) and its glue
# both import.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)

add_library(deluge_instruments_modern_state STATIC)
target_sources(deluge_instruments_modern_state PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${CMAKE_CURRENT_LIST_DIR}/state.cppm)
target_compile_features(deluge_instruments_modern_state PUBLIC cxx_std_23)
target_link_libraries(deluge_instruments_modern_state PUBLIC deluge_plugin_types deluge_effects
                      deluge_instruments_modern_matrix)
target_compile_options(deluge_instruments_modern_state PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
deluge_library_warnings(deluge_instruments_modern_state)

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/audio ${CMAKE_CURRENT_BINARY_DIR}/audio)
