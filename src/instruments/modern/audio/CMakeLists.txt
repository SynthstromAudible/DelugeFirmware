# The modern instrument's render tier (ARM, the library flags). deluge_instruments_modern_matrix: its modulation
# matrix, a target of its own because the instrument's public state imports it and this tier imports the state.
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
