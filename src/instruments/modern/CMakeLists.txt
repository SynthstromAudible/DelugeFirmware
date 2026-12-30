# The modern instrument. deluge_instruments_modern_state: its public state, which its render tier (audio/) and its glue
# both import. deluge_instruments_modern: the plugin glue over the render tier: the instrument, its codec and its
# drawings.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)

add_library(deluge_instruments_modern_state STATIC)
target_sources(deluge_instruments_modern_state PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${CMAKE_CURRENT_LIST_DIR}/state.cppm)
target_compile_features(deluge_instruments_modern_state PUBLIC cxx_std_23)
target_link_libraries(deluge_instruments_modern_state PUBLIC deluge_plugin_types deluge_effects
                      deluge_instruments_modern_matrix deluge_base_text)
target_compile_options(deluge_instruments_modern_state PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
deluge_library_warnings(deluge_instruments_modern_state)

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/audio ${CMAKE_CURRENT_BINARY_DIR}/audio)

file(GLOB _units CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cpp ${CMAKE_CURRENT_LIST_DIR}/*/*.cpp)
list(FILTER _units EXCLUDE REGEX "/audio/")
file(GLOB _modules CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cppm ${CMAKE_CURRENT_LIST_DIR}/*/*.cppm)
list(FILTER _modules EXCLUDE REGEX "/audio/")
list(REMOVE_ITEM _modules ${CMAKE_CURRENT_LIST_DIR}/state.cppm)
add_library(deluge_instruments_modern STATIC ${_units})
target_sources(deluge_instruments_modern PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${_modules})
target_compile_features(deluge_instruments_modern PUBLIC cxx_std_23)
target_link_libraries(deluge_instruments_modern PUBLIC deluge_instruments_modern_audio deluge_instruments_modern_state
                      deluge_instruments_modern_matrix deluge_plugin deluge_serialization deluge_effects
                      deluge_base_text deluge_base_numeric deluge_dsp_core deluge_dsp_vector deluge_dsp_fp)
target_compile_options(deluge_instruments_modern PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
deluge_library_warnings(deluge_instruments_modern)
