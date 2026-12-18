# The DSP library specs (tests/unit/dsp) and the base library's (tests/unit/base: number formatting, division) built
# with UndefinedBehaviorSanitizer's signed-overflow, shift, float-to-int conversion and array-bounds checks, any
# finding fatal.
#
# The host tree builds the same specs, and on the host a plain signed `+` gives the values wrapping_add gives, so an
# overflow there passes unseen. Here the overflow itself fails the spec. A float-to-int conversion out of range is
# likewise undefined, and the targets differ (x86 gives INT32_MIN where the A9's VCVT saturates): here it fails the
# spec on the host, where the host tree would see only a host-only value. The -m32 flags match tests/trees/host, so
# these are the same specs at the same word size. An index outside an array of known size (a lookup table indexed
# with a negative note within the octave, say) quietly reads a neighbour's bytes in the host tree; here it fails the
# spec.
#
# Only the specs are instrumented: CppSpec and argon are made available (by specs.cmake) before the sanitizer flags are
# added, so a finding names the DSP library code or a header it includes, never the test framework.
#
# Gate dsp-ubsan:
#     the DSP library specs (tests/unit/dsp) and the base library's (tests/unit/base) must run without a signed overflow, an out-of-range shift, an
#     out-of-range float-to-int conversion or an out-of-bounds array index under UndefinedBehaviorSanitizer, any
#     finding fatal: on the host a plain signed + gives the values wrapping_add gives, so the host tree cannot see a
#     kernel that overflows where it must wrap, an out-of-range conversion gives a host-only value where the A9
#     saturates, and an out-of-bounds table read gives a neighbour's value. Every spec runs with every check; only the
#     verbatim references' legacy sums are unchecked, per function
cmake_minimum_required(VERSION 3.24)
# import std: CMake builds std and std.compat from the manifest cmake/deluge_std_module.cmake writes here.
set(CMAKE_CXX_STDLIB_MODULES_JSON "${CMAKE_BINARY_DIR}/std_module/modules.json")
project(DelugeDspUbsan)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/ccache.cmake)

if(NOT (UNIX AND NOT APPLE))
  message(FATAL_ERROR "the dsp UBSan tree is Linux only: the specs assume the -m32 host build tests/trees/host uses")
endif()

add_compile_options(-Wno-unknown-warning-option -m32 -mfpmath=sse -msse2 -Og -ggdb3)
add_link_options(-m32)

set(DELUGE_TEST_TREE ubsan)
# Every compile checks the standard library's preconditions (span and container bounds among them), so a read past an
# end fails the spec rather than going unseen at the tree's optimisation level. Tree-wide, not per target: the std
# module is built once for the tree, and libstdc++'s inline code differs under the macro.
add_compile_definitions(_GLIBCXX_ASSERTIONS)
include(${CMAKE_CURRENT_LIST_DIR}/../../support/cmake/specs.cmake)

set(_ubsan -fsanitize=signed-integer-overflow,shift,float-cast-overflow,array-bounds -fno-sanitize-recover=all)
add_compile_options(${_ubsan})
add_link_options(${_ubsan})

# The libraries the dsp specs link, built with the sanitizer options above like every source the specs compile.
include(${DELUGE_REPO_ROOT}/tests/support/cmake/libs.cmake)

enable_testing()
# Every test directory under tests/unit that names this tree (tests/support/cmake/specs.cmake).
deluge_spec_directories(${DELUGE_REPO_ROOT}/tests/unit)

# Every spec runs with every check: the shipping code each one builds is checked whole. The verbatim references the
# filter specs compare against (tests/unit/dsp/reference_filters.h) reproduce the legacy plain signed sums,
# which overflow at full scale as the target's add wraps; each function holding one is marked
# DELUGE_REFERENCE_LEGACY_ARITHMETIC, which drops the overflow check in that body alone.
