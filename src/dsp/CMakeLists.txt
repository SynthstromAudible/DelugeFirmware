# The DSP library: core/ (the vocabulary and the kernel framework), vector/ (the vector machinery), drivers/ (the loops
# that run kernels) and the two backends built on them, fixed/ (the q31 kernels) and float/ (the f32 kernels).

add_subdirectory(core)
add_subdirectory(vector)
add_subdirectory(drivers)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/deluge_library.cmake)

# Configure one numeric backend (fixed/ or float/) as a static library built with the library flags (unity build, no
# LTO so we can inline, ARM mode on hardware). `output` becomes lib<output>.a. A directory of the backend may be a
# module (<dir>.cppm and its partitions in <dir>/), whose implementation units stay out of the unity batches
# (cmake/deluge_std_module.cmake). The module's interfaces import the core, the vector machinery and Argon, so an
# importer's synthesized interfaces reach them through this library's public links.
function(deluge_add_dsp_backend target dir output)
    file(GLOB_RECURSE _srcs CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_LIST_DIR}/${dir}/*.c
        ${CMAKE_CURRENT_LIST_DIR}/${dir}/*.cpp
        ${CMAKE_CURRENT_LIST_DIR}/${dir}/*.s
    )
    file(GLOB_RECURSE _modules CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/${dir}/*.cppm)
    add_library(${target} STATIC ${_srcs})
    if(_modules)
        target_sources(${target} PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES ${_modules})
    endif()
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${output})
    deluge_library_target(${target} ARM)
    target_link_libraries(${target} PUBLIC deluge_dsp_vector deluge_dsp_drivers argon_module)
endfunction()

deluge_add_dsp_backend(deluge_dsp_fixed fixed deluge-dsp-fixed)
# The firmware renders the DX7's modern no-input and bus-input ops through its NEON kernel (fixed/dx7/neon_fm_kernel.s,
# assembled only where the ASM language is enabled: the device build and the ARM spec tree, tests/trees/arm); every
# other build steps the Argon operator the kernel is pinned to.
if(NOT DELUGE_HOST)
    target_compile_definitions(deluge_dsp_fixed PRIVATE DELUGE_DX7_NEON_KERNEL=neon_fm_kernel)
endif()
# The amp model's layers the same way: fixed/amp_model/lite_kernel.s and full_kernel.s, or the portable loops they match
# bit for bit.
if(NOT DELUGE_HOST)
    target_compile_definitions(deluge_dsp_fixed PRIVATE DELUGE_AMP_MODEL_NEON)
endif()
target_link_libraries(deluge_dsp_fixed PUBLIC deluge_base_numeric deluge_base_contract)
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
