# DELUGE_COMMON_COMPILE_OPTIONS — the project's warning set, in one place.
#
# Included by every CMake project that builds Deluge sources, so the same flags apply to the same targets everywhere:
#
#   * the device build   (top-level CMakeLists.txt         -> src/deluge, src/ui/gfx, src/ui, src/base/notify)
#   * the host-sim build (src/platform/host/CMakeLists.txt -> the same subdirectories, plus sim glue)
#   * the host tests     (tests/trees/host/CMakeLists.txt  -> src/ui/gfx, src/ui, src/ui/shell, src/base/notify)
#   * the test trees     (tests/support/cmake/libs.cmake   -> the standalone src/ libraries, src/dsp and
#                         src/synth: host, ARM and UBSan)
#
# MAINTAINER_MODE and the C/C++ standard variables live here too because the generator
# expressions below read them.
#
# Include it once per project, before the add_subdirectory() calls that create the targets:
#   include(${REPO_ROOT}/cmake/deluge_common_options.cmake)
#
# It appends, so a project that has already put something in DELUGE_COMMON_COMPILE_OPTIONS
# (src/platform/host/CMakeLists.txt seeds -fsigned-char) keeps it.

option(MAINTAINER_MODE "Enables all warnings and errors" OFF)

# Project-only compile options (warnings, etc.)
set(DELUGE_C_STANDARD 23)
set(DELUGE_CXX_STANDARD 26)
# Every target made after this builds at the project's standards: a C++ module's importers must match it.
set(CMAKE_C_STANDARD ${DELUGE_C_STANDARD})
set(CMAKE_CXX_STANDARD ${DELUGE_CXX_STANDARD})
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Every target made after this scans its C++ sources for module imports. CMake leaves a scanned source out of its own
# unity build, so the unity-built libraries' batches are cmake/deluge_std_module.cmake's (_deluge_unity_cxx): each batch
# is one scanned source that includes its members.
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
list(APPEND DELUGE_COMMON_COMPILE_OPTIONS
    $<$<AND:$<BOOL:${MAINTAINER_MODE}>,$<CXX_COMPILER_ID:GNU>>:-fanalyzer> # static analysis

    # Warnings (the GCC-only ones guarded: clang rejects them, and the libraries build with -Werror)
    $<$<OR:$<COMPILE_LANG_AND_ID:C,GNU>,$<COMPILE_LANG_AND_ID:CXX,GNU>>:-Warray-bounds=1>
    -Wnull-dereference
    -Wparentheses
    -Wsequence-point
    -Werror=switch
    $<$<BOOL:${MAINTAINER_MODE}>:-Wextra>
    $<$<BOOL:${MAINTAINER_MODE}>:-Wall>
    $<$<BOOL:${MAINTAINER_MODE}>:-Wabi>
    $<$<BOOL:${MAINTAINER_MODE}>:-Wpedantic>
    $<$<CONFIG:DEBUG>:-Wno-psabi>
    $<$<CONFIG:DEBUG>:-Wno-unused-parameter>

    $<$<CONFIG:DEBUG>:-Werror=write-strings>

    # Offsetof for non standard types is supported in GCC,
    # if another compiler does not support it they are obligated to error

    # Stack usage
    # tracked for diagnostic usage. We have a 32k stack so it's not that important
    # primarily concerned with unbounded stack use
    $<$<OR:$<COMPILE_LANG_AND_ID:C,GNU>,$<COMPILE_LANG_AND_ID:CXX,GNU>>:-Wstack-usage=2000>
)

include(${CMAKE_CURRENT_LIST_DIR}/deluge_std_module.cmake)
