# deluge_dsp_core — the DSP library's vocabulary (the fixed-point formats, samples, block spans, stereo frames) and the
# kernel framework, as the module deluge.dsp.core (../core.cppm and its partitions here), and the drivers that run
# kernels (Mono, Linked, Stereo, Control, Chain, Poly, Bank) and the vector machinery, headers here. Rules: README.md.
add_library(deluge_dsp_core STATIC)
target_sources(deluge_dsp_core PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}/.. FILES
    ../core.cppm
    blocks.cppm
    buffer_view.cppm
    concepts.cppm
    fixed_point.cppm
    frame.cppm
    kernel.cppm
    lanes.cppm
    mode.cppm
    pack.cppm
    phasor.cppm
    stereo_pair.cppm
    wrapping.cppm
)
target_compile_features(deluge_dsp_core PUBLIC cxx_std_23)

target_include_directories(deluge_dsp_core PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/../..        # src        : so #include "dsp/core/..." resolves
)

# argon's usage requirements (the NEON/SIMDe vector wrappers) propagate to every backend that links core: the drivers
# and the vector headers use them.
target_link_libraries(deluge_dsp_core PUBLIC argon_module deluge_base_modules)
