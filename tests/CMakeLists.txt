cmake_minimum_required(VERSION 3.24)
project(DelugeTests)

# A compile database for clangd, which tests/.clangd points at in build/tests.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if (WIN32 AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Gcc")
    # CPPUTEST_PLATFORM defaults to Gcc, which causes the test binaries to
    # segfault on Windows/Clang builds, since they use the stdlib from MSVC.
    set(CPPUTEST_PLATFORM VisualCpp)
endif ()

set(DELUGE_C_STANDARD 23)
set(DELUGE_CXX_STANDARD 23)

enable_testing()

include(FetchContent)

# The DSP headers are written against Argon. Keep this tag in sync with lib/CMakeLists.txt.
FetchContent_Declare(argon
  GIT_REPOSITORY https://github.com/stellar-aria/argon
  GIT_TAG 4b8efc4f4f21595d454e415fb619dd91223c0400
)
FetchContent_MakeAvailable(argon)

# Argon falls back to SIMDe's <arm/neon.h> shim when the host isn't ARM, which is
# what lets the DSP headers build (and be specced) on a normal x86 dev machine.
FetchContent_Declare(simde
  GIT_REPOSITORY https://github.com/simd-everywhere/simde
  GIT_TAG v0.8.2
)
FetchContent_MakeAvailable(simde)

add_compile_options(-Wno-unknown-warning-option)
# Undefined behaviour stops the test which reaches it. CI runs the unit, instrument and parameter tests built so.
option(TESTS_UBSAN "Build the tests with UBSan, stopping at the first undefined behaviour" OFF)
if (TESTS_UBSAN)
    add_compile_options(-fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    add_link_options(-fsanitize=undefined)
endif ()
# Builds the fuzzers on the firmware (unit/instruments/FUZZING.md): clang only, with the firmware's code instrumented for
# libFuzzer's edge coverage. DELUGE_FUZZ_RUNTIME names a libFuzzer built for the tests' 32-bit target, where the
# toolchain has none for it; otherwise the toolchain's own is linked (-fsanitize=fuzzer).
option(DELUGE_FUZZ "Build the fuzzers on the firmware, with clang and libFuzzer" OFF)
set(DELUGE_FUZZ_RUNTIME "" CACHE FILEPATH "libFuzzer built for the tests' 32-bit target, if the toolchain has none")
if (DELUGE_FUZZ AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "DELUGE_FUZZ needs clang")
endif ()
# The fuzzers look for what a test build for the device stops on: a release build's (NDEBUG), with the development
# checks (ALPHA_OR_BETA_VERSION) but not the debug build's node order checks (ENABLE_SEQUENTIALITY_TESTS), which would
# stop a run on what the device doesn't check. DELUGE_FUZZ_DEBUG_CHECKS keeps them.
option(DELUGE_FUZZ_DEBUG_CHECKS "Fuzz with the firmware's debug build checks" OFF)
if (DELUGE_FUZZ AND NOT DELUGE_FUZZ_DEBUG_CHECKS)
    add_compile_definitions(NDEBUG)
endif ()
#needs to support -m32 since the memory tests assume a 32 bit architecture
if (UNIX AND NOT APPLE)
    add_compile_options(-m32 -Og -ggdb3)
    add_link_options(-m32)
    # SIMDe's half floats need SSE2, which clang assumes on 32-bit x86 only for a target which has it. The firmware
    # checks its parameters' file names at compile time (validateParams() in param.cpp), past clang's default steps.
    if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(-msse2 $<$<COMPILE_LANGUAGE:CXX>:-fconstexpr-steps=100000000>)
    endif ()
    add_subdirectory(32bit_unit_tests)
endif ()
add_subdirectory(oled_handshake)
add_subdirectory(cv_gate)
add_subdirectory(spec)
add_subdirectory(unit)
# The tests built on the firmware above its hardware: its sources need 32-bit pointers, as the firmware's are.
if (UNIX AND NOT APPLE)
    add_subdirectory(unit/firmware)
    add_subdirectory(unit/instruments)
    add_subdirectory(unit/parameters)
endif ()
add_subdirectory(hardware)

add_subdirectory(section_reorder)
