# The sample conversion as the A9 builds it carries real NEON: convert.cpp's object holds a vcvt.s32.f32, the
# float-to-int conversion argon's vectorised loops lower to, which a scalar fallback would not. The ARM tree only, from
# the conversion kernels library tests/support/cmake/libs.cmake defines.
deluge_test_directory(TREES arm)
add_custom_target(sample_convert_kernels ALL DEPENDS deluge_storage_audio_stream_kernels)
find_program(LLVM_OBJDUMP NAMES llvm-objdump REQUIRED)
add_test(NAME sample_convert_neon
         COMMAND ${CMAKE_COMMAND} -DOBJDUMP=${LLVM_OBJDUMP} "-DOBJECTS=$<TARGET_OBJECTS:deluge_storage_audio_stream_kernels>"
                 -P ${CMAKE_CURRENT_LIST_DIR}/neon_check.cmake)
