# deluge_synth: the Deluge synth library — the per-voice sources and the modulation core, and (with the voice lift)
# the L1 engines and the L2 voice kernel. Built with the library flags, below the app.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/deluge_library.cmake)

file(GLOB_RECURSE _synth_srcs CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/*.cpp)
add_library(deluge_synth STATIC ${_synth_srcs})
deluge_library_target(deluge_synth ARM)
target_include_directories(deluge_synth PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
# src/deluge stays on the path for three app headers: the modulation core's modulation/params/param.h (the mod matrix's
# first milestone cuts it), the lookup tables and the input source's allocator seam. The synth's own words are in
# synth/types/ and synth/modulation/patch_source.h; the synth-boundary and synth-no-definitions rules
# (scripts/layers.toml) hold it to that.
target_include_directories(deluge_synth PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../deluge)
target_link_libraries(deluge_synth PUBLIC deluge_dsp deluge_plugin_types deluge_base PRIVATE argon_module etl::etl)
