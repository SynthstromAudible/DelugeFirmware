# Main's build of the DSP library code shared with `next` (see README.md). core/ is next's CMakeLists, copied; this
# file is main's own: next builds fixed/ through its library cmake helpers, which main doesn't have.
add_subdirectory(core)

# The fixed-point backend, built like main's deluge_dsp: unity build, no LTO so it can inline, ARM mode
file(GLOB_RECURSE deluge_dsp_fixed_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/fixed/*.cpp
)
add_library(deluge_dsp_fixed STATIC ${deluge_dsp_fixed_SOURCES})
set_target_properties(deluge_dsp_fixed
    PROPERTIES
        CXX_STANDARD ${DELUGE_CXX_STANDARD}
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS ON
        UNITY_BUILD true
)
target_link_libraries(deluge_dsp_fixed PUBLIC deluge_dsp_core)
target_compile_options(deluge_dsp_fixed PRIVATE
    ${DELUGE_COMMON_COMPILE_OPTIONS}
    "-fno-lto"
    "-finline-functions"
    "-marm"
)
