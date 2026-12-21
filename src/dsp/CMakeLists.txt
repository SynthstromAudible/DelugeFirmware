# The DSP library: core/ (the vocabulary and the kernel framework), vector/ (the vector machinery), drivers/ (the loops
# that run kernels) and the two backends built on them, fixed/ (the q31 kernels) and float/ (the f32 kernels).

add_subdirectory(core)
add_subdirectory(vector)
add_subdirectory(drivers)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/deluge_library.cmake)

# Configure one numeric backend (fixed/ or float/) as a static library built with the library flags (unity build, no
# LTO so we can inline, ARM mode on hardware). `output` becomes lib<output>.a.
function(deluge_add_dsp_backend target dir output)
    file(GLOB_RECURSE _srcs CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_LIST_DIR}/${dir}/*.c
        ${CMAKE_CURRENT_LIST_DIR}/${dir}/*.cpp
        ${CMAKE_CURRENT_LIST_DIR}/${dir}/*.s
    )
    add_library(${target} STATIC ${_srcs})
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${output})
    deluge_library_target(${target} ARM)
    target_link_libraries(${target} PUBLIC deluge_dsp_vector deluge_dsp_drivers)
    target_link_libraries(${target} PRIVATE argon_module)
endfunction()

deluge_add_dsp_backend(deluge_dsp_fixed fixed deluge-dsp-fixed)
# The firmware renders the DX7's modern no-input and bus-input ops through its NEON kernel (fixed/dx7/neon_fm_kernel.s,
# assembled only where the ASM language is enabled: the device build and the ARM spec tree, tests/trees/arm); every
# other build steps the Argon operator the kernel is pinned to.
if(NOT DELUGE_HOST)
    target_compile_definitions(deluge_dsp_fixed PRIVATE DELUGE_DX7_NEON_KERNEL=neon_fm_kernel)
endif()
target_link_libraries(deluge_dsp_fixed PRIVATE deluge_base_numeric deluge_base_contract)
deluge_add_dsp_backend(deluge_dsp_float float deluge-dsp-float)

# Umbrella: link deluge_dsp to pull in the core interface plus both backends.
add_library(deluge_dsp INTERFACE)
target_link_libraries(deluge_dsp INTERFACE
    deluge_dsp_core
    deluge_dsp_vector
    deluge_dsp_drivers
    deluge_dsp_fixed
    deluge_dsp_float
)
