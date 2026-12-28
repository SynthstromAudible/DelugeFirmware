# The modern instrument's render tier (ARM, the library flags). deluge_instruments_modern_matrix: its modulation
# matrix, a target of its own because the instrument's public state imports it.
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/deluge_library.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/library_warnings.cmake)

file(GLOB _matrix_units CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/matrix/*.cpp)
file(GLOB _matrix_modules CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/matrix.cppm ${CMAKE_CURRENT_LIST_DIR}/matrix/*.cppm)
add_library(deluge_instruments_modern_matrix STATIC ${_matrix_units})
target_sources(deluge_instruments_modern_matrix PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${_matrix_modules})
deluge_library_target(deluge_instruments_modern_matrix ARM)
target_link_libraries(deluge_instruments_modern_matrix PUBLIC deluge_dsp_core deluge_dsp_vector deluge_dsp_fp
                      deluge_plugin_types deluge_base_contract)
deluge_library_warnings(deluge_instruments_modern_matrix)

# deluge_instruments_modern_audio: the rest of the tier: the voice pool and the engine rows.
file(GLOB_RECURSE _units CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cpp)
list(FILTER _units EXCLUDE REGEX "/matrix/")
file(GLOB_RECURSE _modules CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cppm)
list(FILTER _modules EXCLUDE REGEX "/matrix(/|\\.cppm$)")
add_library(deluge_instruments_modern_audio STATIC ${_units})
target_sources(deluge_instruments_modern_audio PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${_modules})
deluge_library_target(deluge_instruments_modern_audio ARM)
target_link_libraries(deluge_instruments_modern_audio PUBLIC deluge_dsp_core deluge_dsp_vector deluge_dsp_drivers
                      deluge_dsp_fp deluge_base_contract deluge_base_text deluge_base_numeric deluge_plugin_types
                      deluge_effects deluge_instruments_modern_state
                      deluge_instruments_modern_matrix)
deluge_library_warnings(deluge_instruments_modern_audio)
