# deluge_instruments_classic_audio: the Deluge instrument's render tier (ARM, the library flags): its backend, sources,
# engines and voice, its modulation matrix, envelopes and LFOs. Private to the instrument: the host and the UI see it
# through the instrument's public modules only. src/deluge stays on its private path for the app headers its ported
# families still include (the param runtime's numbering, the lookup tables, the input source's allocator seam); the
# family rewrites take them out.
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/deluge_library.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/library_warnings.cmake)

file(GLOB_RECURSE _units CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cpp)
file(GLOB_RECURSE _modules CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cppm)
add_library(deluge_instruments_classic_audio STATIC ${_units})
if(_modules)
  target_sources(deluge_instruments_classic_audio PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
                 FILES ${_modules})
endif()
# The UI tier's drawing data stands outside the unity batches: in one it shifts the batches after it and is linked
# into whatever needs a batch-mate (a spec that reaches the drawing data then pulls in the live input and its allocator
# seam).
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/engines/drawing/classic_drawing.cpp
                            ${CMAKE_CURRENT_LIST_DIR}/engines/drawing/frame_cache.cpp
                            PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
deluge_library_target(deluge_instruments_classic_audio ARM)
target_include_directories(deluge_instruments_classic_audio PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../../..)
target_include_directories(deluge_instruments_classic_audio PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../../deluge)
target_link_libraries(deluge_instruments_classic_audio
    PUBLIC deluge_dsp deluge_plugin_types deluge_plugin deluge_base deluge_synth_source deluge_synth_engine
           deluge_synth_voice deluge_instruments_classic_public
    PRIVATE argon_module etl::etl)
