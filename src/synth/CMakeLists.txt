# deluge_synth: the Deluge synth library — the per-voice sources and the modulation core, and (with the voice lift)
# the L1 engines and the L2 voice kernel. Built with the library flags, below the app.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/deluge_library.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)

# The contracts every instrument's code implements: three small modules (<name>.cppm and its partitions in <name>/)
# over the standard library, the DSP core and the plugin types.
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

file(GLOB_RECURSE _synth_srcs CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cpp)
add_library(deluge_synth STATIC ${_synth_srcs})
# The UI tier's drawing data stands outside the unity batches: in one it shifts the batches after it and is linked
# into whatever needs a batch-mate (a spec that reaches the drawing data then pulls in the live input and its allocator seam).
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/engines/drawing/classic_drawing.cpp
                            ${CMAKE_CURRENT_LIST_DIR}/engines/drawing/frame_cache.cpp
                            PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
deluge_library_target(deluge_synth ARM)
target_include_directories(deluge_synth PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
# src/deluge stays on the path for three app headers: the modulation core's modulation/params/param.h (the mod matrix's
# first milestone cuts it), the lookup tables and the input source's allocator seam. The synth's words are the
# instrument's public deluge.instruments.classic.types and synth/modulation/patch_source.h; the synth-boundary and
# synth-no-definitions rules (scripts/layers.toml) hold it to that.
target_include_directories(deluge_synth PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../deluge)
target_link_libraries(deluge_synth
    PUBLIC deluge_dsp deluge_plugin_types deluge_plugin deluge_base deluge_synth_source deluge_synth_engine
           deluge_synth_voice deluge_instruments_classic_public
    PRIVATE argon_module etl::etl)
