# The fixed-point core (src/dsp/core) on the A9 itself, so the ARM tree alone builds this directory: every
# fixed-point operation (and its portable twin) must match the A9 instruction it stands for (fixed_point_isa_spec.cpp),
# and must compile, at the shipping image's codegen flags, to the instruction its comment names (the probe below).
deluge_specs_driver(dsp_core_specs TREES arm NEON
  INCLUDES ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/src)

# Every fixed-point operation must compile to the instruction its comment names, in both instruction sets the image
# uses: Thumb-2 (the app's TUs) and ARM (the DSP library's libraries). Both probes take -O2 -fno-inline-functions, which
# inlines only always_inline functions: stricter than either of the image's inliners (the app's threshold of 5, the
# libraries' default with -fno-lto), so an operation that inlines here inlines in both. The image is bare metal, so
# neither the Linux toolchain's stack protector nor its PIC applies.
set(_fixed_point_probe_options
  -O2
  -mcpu=cortex-a9
  -mfpu=neon-fp16
  -mfloat-abi=hard
  -funsafe-math-optimizations
  -fno-inline-functions
  -ffunction-sections
  -fsigned-char
  -fno-stack-protector
  -fno-pic
)
foreach(_mode arm thumb)
  add_library(fixed_point_probe_${_mode} OBJECT fixed_point_probe.cpp)
  target_include_directories(fixed_point_probe_${_mode} PRIVATE ${DELUGE_REPO_ROOT}/src/deluge ${DELUGE_REPO_ROOT}/src)
  # The vector probes: this target has a real <arm_neon.h>, so argon needs nothing more.
  target_link_libraries(fixed_point_probe_${_mode} PRIVATE argon)
  target_compile_options(fixed_point_probe_${_mode} PRIVATE ${_fixed_point_probe_options} -m${_mode})
  # The device's flags change the language (-fsigned-char): std is built again with them (cmake/deluge_std_module.cmake).
  set_target_properties(fixed_point_probe_${_mode} PROPERTIES POSITION_INDEPENDENT_CODE OFF DELUGE_STD_OWN TRUE)
endforeach()

find_program(LLVM_OBJDUMP NAMES llvm-objdump REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME fixed_point_codegen
         COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/check_codegen.py ${LLVM_OBJDUMP}
                 $<TARGET_OBJECTS:fixed_point_probe_arm> $<TARGET_OBJECTS:fixed_point_probe_thumb>)
