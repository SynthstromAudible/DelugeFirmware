# deluge_dsp_core — the DSP library's vocabulary (the fixed-point formats, samples, block spans, stereo frames) and the
# kernel framework, as the module deluge.dsp.core (../core.cppm and its partitions here). Rules: README.md.
add_library(deluge_dsp_core STATIC)
target_sources(deluge_dsp_core PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}/.. FILES
    ../core.cppm
    blocks.cppm
    buffer_view.cppm
    channel_select.cppm
    concepts.cppm
    fixed_point.cppm
    frame.cppm
    kernel.cppm
    lanes.cppm
    mode.cppm
    pack.cppm
    phasor.cppm
    stereo_pair.cppm
    supersaw_tuning.cppm
    wrapping.cppm
)
target_compile_features(deluge_dsp_core PUBLIC cxx_std_23)

target_include_directories(deluge_dsp_core PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/../..        # src: every DSP consumer's include root (#include "dsp/...")
)

# deluge.dsp.core reaches no Argon: deluge.dsp.vector and deluge.dsp.drivers build on it with Argon. The base modules
# bring the contract the kernels audit their inputs with.
target_link_libraries(deluge_dsp_core PUBLIC deluge_base_numeric deluge_base_contract)
