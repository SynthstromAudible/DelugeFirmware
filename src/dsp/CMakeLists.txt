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

# The Keos engine (src/dsp/keos): float32, so not under fixed/ — its own target, linked into deluge_dsp
file(GLOB_RECURSE deluge_dsp_keos_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_LIST_DIR}/keos/*.cpp
)
add_library(deluge_dsp_keos STATIC ${deluge_dsp_keos_SOURCES})
set_target_properties(deluge_dsp_keos
    PROPERTIES
        CXX_STANDARD ${DELUGE_CXX_STANDARD}
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS ON
        UNITY_BUILD true
)
target_link_libraries(deluge_dsp_keos PUBLIC deluge_dsp_core)
target_compile_options(deluge_dsp_keos PRIVATE
    ${DELUGE_COMMON_COMPILE_OPTIONS}
    "-fno-lto"
    "-finline-functions"
    "-marm"
    # The Keos engine is a per-sample float loop full of software tanh/exp2 and divides. Debug's -Og is far too
    # slow for it (CPU overload / popping at a couple of notes); -O2 is release-only by default, so force it here
    # and the engine is fast in every config. Later -O flag wins, and target options follow the global ones.
    "-O2"
)
