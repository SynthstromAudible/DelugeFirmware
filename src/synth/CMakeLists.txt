# deluge_synth_*: the contracts every instrument's code implements: three small modules over the standard library, the DSP
# core and the plugin types. Nothing here names a backend, an instrument or the app.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)

# Each contract is <name>.cppm and its partitions in <name>/.
foreach(_contract source engine voice)
    file(GLOB _units CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/${_contract}.cppm
         ${CMAKE_CURRENT_LIST_DIR}/${_contract}/*.cppm)
    add_library(deluge_synth_${_contract} STATIC)
    target_sources(deluge_synth_${_contract} PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
                   FILES ${_units})
    target_compile_features(deluge_synth_${_contract} PUBLIC cxx_std_23)
    deluge_library_warnings(deluge_synth_${_contract})
endforeach()
target_link_libraries(deluge_synth_voice PUBLIC deluge_dsp_core deluge_plugin_types)
