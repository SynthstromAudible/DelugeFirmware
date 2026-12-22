# deluge_dsp_vector — the DSP library's vector machinery, the module deluge.dsp.vector (../vector.cppm and its
# partitions here): the fixed-point vector types (QVec), stereo vectors, the vector steps, the float lane packs, the u32
# phase packs and the scalar forms of the NEON reciprocal estimates. Built on deluge.dsp.core and Argon (NEON on the
# device, SIMDe on a host).
add_library(deluge_dsp_vector STATIC)
target_sources(deluge_dsp_vector PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}/.. FILES
    ../vector.cppm
    fixed_point.cppm
    pack_f32.cppm
    recip_estimate.cppm
    step.cppm
    stereo.cppm
    u32_pack.cppm
)
target_compile_features(deluge_dsp_vector PUBLIC cxx_std_23)
target_link_libraries(deluge_dsp_vector PUBLIC deluge_dsp_core argon_module)
