# The device toolchain file.
#
# Builds the firmware with the dbt toolchain's LLVM (Arm Toolchain for Embedded: clang, its integrated assembler, lld
# and llvm binutils) for armv7a-none-eabihf. The C and C++ runtimes come from one of the toolchain's two sysroots,
# picked by DELUGE_RUNTIMES (cmake/deluge_runtimes.cmake):
#   gnu   arm-none-eabi-gcc/: newlib, libstdc++, libsupc++ and libgcc, from its prebuilt NEON hard-float multilib
#         (thumb/v7-a+simd/hard), which matches this firmware's flags exactly.
#   llvm  llvm-runtimes/: picolibc, compiler-rt's builtins, libunwind, libc++abi and libc++, built by the toolchain
#         for exactly this firmware's flags (its flags.txt lists them), installed flat: no multilib to select.

set(CMAKE_SYSTEM_NAME               Generic)
set(CMAKE_SYSTEM_PROCESSOR          arm)

if(DEFINED ENV{DBT_TOOLCHAIN_PATH})
  set(TOOLCHAIN_ROOT $ENV{DBT_TOOLCHAIN_PATH})
else()
  set(TOOLCHAIN_ROOT ".")
endif()

if(DEFINED ENV{DELUGE_FW_ROOT})
  set(FIRMWARE_ROOT $ENV{DELUGE_FW_ROOT})
else()
  set(FIRMWARE_ROOT ${CMAKE_SOURCE_DIR})
endif()

file(READ ${FIRMWARE_ROOT}/toolchain/REQUIRED_VERSION TOOLCHAIN_VERSION)
string(STRIP ${TOOLCHAIN_VERSION} TOOLCHAIN_VERSION)

set(TOOLCHAIN_TRIPLE ${CMAKE_HOST_SYSTEM_NAME})
string(TOLOWER ${TOOLCHAIN_TRIPLE} TOOLCHAIN_TRIPLE)
set(TOOLCHAIN_TRIPLE "${TOOLCHAIN_TRIPLE}-${CMAKE_HOST_SYSTEM_PROCESSOR}")

cmake_path(SET DELUGE_TOOLCHAIN_DIR ${TOOLCHAIN_ROOT}/toolchain/v${TOOLCHAIN_VERSION}/${TOOLCHAIN_TRIPLE})
cmake_path(ABSOLUTE_PATH DELUGE_TOOLCHAIN_DIR)
set(ARM_TOOLCHAIN_ROOT ${DELUGE_TOOLCHAIN_DIR}/arm-none-eabi-gcc)
set(DELUGE_ATFE_BIN ${DELUGE_TOOLCHAIN_DIR}/atfe/bin)

# The device's C and C++ runtimes (cmake/deluge_runtimes.cmake). try_compile re-reads this file with only the
# variables CMAKE_TRY_COMPILE_PLATFORM_VARIABLES names, so the setting is passed on there too.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/deluge_runtimes.cmake)
set(DELUGE_RUNTIMES llvm CACHE STRING "The device's C and C++ runtimes: gnu (GCC's newlib, libgcc, libstdc++) or llvm (picolibc, libc++)")
set_property(CACHE DELUGE_RUNTIMES PROPERTY STRINGS ${DELUGE_RUNTIMES_CHOICES})
deluge_check_runtimes("${DELUGE_RUNTIMES}")
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES DELUGE_RUNTIMES)

if(DELUGE_RUNTIMES STREQUAL "llvm")
  set(DELUGE_SYSROOT ${DELUGE_TOOLCHAIN_DIR}/llvm-runtimes)
else()
  set(DELUGE_SYSROOT ${ARM_TOOLCHAIN_ROOT}/arm-none-eabi)
endif()

# The GCC multilib these flags select. Clang does NOT implement GCC's multilib
# selection for Arm (it warns -Wmultilib-not-found and otherwise reaches for the
# soft-float base multilib), so every gnu path below is named explicitly.
set(DELUGE_MULTILIB "thumb/v7-a+simd/hard")

# libstdc++ headers are per-multilib: bits/c++config.h exists once per variant
# AND as a soft-float base copy. Without the explicit include below, clang either
# errors ('bits/c++config.h' file not found) or silently takes the soft-float
# copy. Discover the version dir rather than hardcoding GCC's version.
if(DELUGE_RUNTIMES STREQUAL "gnu")
  file(GLOB DELUGE_CXX_INCLUDE_DIRS ${DELUGE_SYSROOT}/include/c++/*)
  list(GET DELUGE_CXX_INCLUDE_DIRS 0 DELUGE_CXX_INCLUDE)
  file(GLOB DELUGE_GCC_LIB_DIRS ${ARM_TOOLCHAIN_ROOT}/lib/gcc/arm-none-eabi/*)
  list(GET DELUGE_GCC_LIB_DIRS 0 DELUGE_GCC_LIB)
endif()

# Every LLVM tool from the toolchain's atfe/bin, or from DELUGE_LLVM_ROOT's install when that is set
# (cmake/deluge_llvm_tools.cmake). The sysroot is the same either way.
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/deluge_llvm_tools.cmake)
foreach(tool IN ITEMS clang clang++ clang-scan-deps ld.lld llvm-ar llvm-ranlib llvm-objcopy llvm-objdump llvm-nm llvm-size llvm-strip)
  string(TOUPPER "DELUGE_${tool}" var)
  string(REPLACE "++" "XX" var "${var}")
  string(REGEX REPLACE "[^A-Z_]" "_" var "${var}")
  deluge_find_llvm_tool(${var} ${tool} "${DELUGE_ATFE_BIN}")
endforeach()
deluge_report_llvm_root("${DELUGE_ATFE_BIN}")

set(CMAKE_C_COMPILER   ${DELUGE_CLANG}   CACHE FILEPATH "Path to C Compiler.")
set(CMAKE_CXX_COMPILER ${DELUGE_CLANGXX} CACHE FILEPATH "Path to C++ Compiler.")
# The integrated assembler: the assembly sources assemble to the same bytes as with GNU as.
set(CMAKE_ASM_COMPILER ${DELUGE_CLANG}   CACHE FILEPATH "Path to ASM compiler.")
# The C++ module scanner of the same clang: one from PATH would scan with another compiler's front end.
set(CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS ${DELUGE_CLANG_SCAN_DEPS} CACHE FILEPATH "Path to clang-scan-deps.")

set(CMAKE_AR      ${DELUGE_LLVM_AR}       CACHE FILEPATH "Path to archiver.")
set(CMAKE_LINKER  ${DELUGE_LD_LLD}        CACHE FILEPATH "Path to linker.")
set(CMAKE_OBJCOPY ${DELUGE_LLVM_OBJCOPY}  CACHE FILEPATH "Path to objcopy.")
set(CMAKE_RANLIB  ${DELUGE_LLVM_RANLIB}   CACHE FILEPATH "Path to ranlib.")
set(CMAKE_SIZE    ${DELUGE_LLVM_SIZE}     CACHE FILEPATH "Path to size.")
set(CMAKE_STRIP   ${DELUGE_LLVM_STRIP}    CACHE FILEPATH "Path to strip.")
set(CMAKE_NM      ${DELUGE_LLVM_NM}       CACHE FILEPATH "Path to list symbols.")
set(CMAKE_OBJDUMP ${DELUGE_LLVM_OBJDUMP}  CACHE FILEPATH "Path to dump objects.")

# Static library: clang cannot drive a bare-metal link without the explicit
# library paths, and deluge_app is an OBJECT library anyway.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CMAKE_ASM_FLAGS_RELEASE "-DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_C_FLAGS_RELEASE   "-DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-DNDEBUG" CACHE STRING "" FORCE)

# Architecture. -mfpu=neon-fp16 rather than -mfpu=neon:
#
# LLVM's own cortex-a9 model enables +fp16 by default, so rustc has it on while
# clang's -mfpu=neon explicitly turns it OFF. That single difference makes the
# Rust callee's feature set a non-subset of the C++ caller's, and LLVM then
# refuses every cross-language inline — the whole point of the lld/LTO work.
# neon-fp16 also replaces a `bl __aeabi_h2f` call with one vcvtb.f32.f16, and
# selects the same thumb/v7-a+simd/hard multilib.
#
# Half-precision is a property of the Cortex-A9 core, not of Renesas' integration:
# the NEON MPE this part demonstrably has (existing builds run with -mfpu=neon)
# brings VFPv3 with the half-precision extension. Both toolchains agree
# independently — LLVM's cortex-a9 model enables +fp16 by default, and GCC's
# -mfpu=auto for -mcpu=cortex-a9 reports __ARM_FP=14 (half+single+double) where
# the explicit -mfpu=neon reports 12. So -mfpu=neon is subtracting a capability
# the CPU has, and neon-fp16 restores it.
# -mno-unaligned-access: REQUIRED, and it must stay in lockstep with the Rust side.
#
# Without it the optimiser merges byte accesses into one wide load/store — e.g. a `char*`
# memcpy of 4 bytes becomes a single `ldr`. That is only valid where unaligned access is
# permitted, and on this part it is not: an unaligned `ldr` faults when SCTLR.A is set, and an
# unaligned `ldrd`/`ldm` faults regardless of SCTLR.A. The observed symptom was a boot-time DABT
# with DFSR=0x1 (alignment fault) inside `core::fmt::write`, reached from the RTT writer, on a
# perfectly legal `&str` that happened to sit at an odd address — string data is align-1, so
# there was no bug at the call site at all, only codegen assuming a capability the hardware does
# not offer here.
#
# Keep this identical to `src/platform/device/armv7a-deluge-eabihf.json`'s `+strict-align`. The custom
# Rust target exists to make the two feature sets MATCH (LLVM only inlines across languages when
# the callee's features are a subset of the caller's), so adding strict-align to one side alone
# silently switches cross-language inlining back off — which is the whole reason that target
# exists. Change both or neither.
set(ARCH_FLAGS
  --target=armv7a-none-eabihf
  -mcpu=cortex-a9
  -mfpu=neon-fp16
  -mfloat-abi=hard
  -mthumb
  -mlittle-endian
  -mno-unaligned-access
)

# The runtimes' sysroot. The GCC one is named in full because clang will not infer any of it.
if(DELUGE_RUNTIMES STREQUAL "llvm")
  set(SYSROOT_FLAGS --sysroot=${DELUGE_SYSROOT})
else()
  set(SYSROOT_FLAGS
    --sysroot=${DELUGE_SYSROOT}
    --gcc-toolchain=${ARM_TOOLCHAIN_ROOT}
  )
endif()
# The C++ library is C++'s alone: a C compile ignores -stdlib and warns that it did.
if(DELUGE_RUNTIMES STREQUAL "llvm")
  set(CXX_LIBRARY_FLAGS -stdlib=libc++)
else()
  set(CXX_LIBRARY_FLAGS -stdlib=libstdc++)
endif()

# Per-flag genexes rather than one wrapping the whole list: a list inside a
# generator expression keeps its semicolons and arrives as a single argument.
# Assembly takes the architecture only: hand-written assembly includes no headers and links nothing.
foreach(flag IN LISTS ARCH_FLAGS)
  add_compile_options(${flag})
endforeach()
foreach(flag IN LISTS SYSROOT_FLAGS)
  add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:${flag}>")
endforeach()
foreach(flag IN LISTS CXX_LIBRARY_FLAGS)
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:${flag}>")
endforeach()

add_link_options(${ARCH_FLAGS} ${SYSROOT_FLAGS} ${CXX_LIBRARY_FLAGS})

# The shared warning set names GCC-only options (-Warray-bounds=1,
# -Wstack-usage=). They are harmless but produce a warning per translation unit.
add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-Wno-unknown-warning-option>)

# Multilib-correct libstdc++ configuration header (C++ only).
if(DELUGE_RUNTIMES STREQUAL "gnu")
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-isystem${DELUGE_CXX_INCLUDE}/arm-none-eabi/${DELUGE_MULTILIB}>)
endif()

add_compile_options(
  -fmessage-length=0
)

# validateParams()'s static_assert in modulation/params/param.cpp walks far
# enough to exceed clang's default constexpr budget (GCC's is higher). This is
# an evaluation-limit difference, not a defect in the assertion.
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fconstexpr-steps=100000000>)

# -mthumb-interwork has no clang equivalent and is a no-op on v7-A, so it is
# dropped rather than translated.

set(CMAKE_FIND_ROOT_PATH ${DELUGE_SYSROOT})
set(CMAKE_SYSROOT ${DELUGE_SYSROOT})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
