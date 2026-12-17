# DELUGE_RUNTIMES: which C and C++ runtimes the device links, chosen at configure.
#   gnu   the toolchain's arm-none-eabi-gcc/: newlib, libgcc, libstdc++
#   llvm  the toolchain's llvm-runtimes/: picolibc, compiler-rt's builtins, libunwind, libc++abi, libc++

set(DELUGE_RUNTIMES_CHOICES gnu llvm)

function(deluge_check_runtimes value)
  if(NOT value IN_LIST DELUGE_RUNTIMES_CHOICES)
    message(FATAL_ERROR "DELUGE_RUNTIMES is '${value}': it must be gnu or llvm")
  endif()
endfunction()
