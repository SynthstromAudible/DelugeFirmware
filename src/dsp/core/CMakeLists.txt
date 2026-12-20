# deluge_dsp_core — the DSP library's vocabulary (the fixed-point formats, samples, block spans, stereo frames), the
# kernel framework and the drivers that run kernels (Mono, Linked, Stereo, Control, Chain, Poly, Bank). Header-only,
# so an INTERFACE target. Rules: README.md.
add_library(deluge_dsp_core INTERFACE)

target_include_directories(deluge_dsp_core INTERFACE
    ${CMAKE_CURRENT_LIST_DIR}/../..        # src        : so #include "dsp/core/..." resolves
)

# argon's usage requirements (the NEON/SIMDe vector wrappers) propagate to every
# backend that links core.
target_link_libraries(deluge_dsp_core INTERFACE argon deluge_base_modules)
