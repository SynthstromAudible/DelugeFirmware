# deluge_dsp_drivers — the loops that run a kernel over a block, the module deluge.dsp.drivers (../drivers.cppm and its
# partitions here): Mono, Linked, Stereo, Control, Chain, Poly and Bank. Built on deluge.dsp.core and
# deluge.dsp.vector, which it does not re-export: an importer that names their types imports them itself.
add_library(deluge_dsp_drivers STATIC)
target_sources(deluge_dsp_drivers PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}/.. FILES
    ../drivers.cppm
    bank.cppm
    chain.cppm
    control.cppm
    copies.cppm
    linked.cppm
    mono.cppm
    poly.cppm
    poly_kernel.cppm
    sample_lanes.cppm
    stereo.cppm
)
target_compile_features(deluge_dsp_drivers PUBLIC cxx_std_23)
target_link_libraries(deluge_dsp_drivers PUBLIC deluge_dsp_core deluge_dsp_vector argon_module)
