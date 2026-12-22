# Gate snapshot-primitive-tsan:
#     the publish spine's primitives (Publication<T>, SpscRing<E,N>), the audio-owned list, the retire list and the
#     containers the render walks must be race-free under concurrent stress, every compile and link under
#     ThreadSanitizer, any report fatal
#
# The host's ThreadSanitizer tree: the stress binaries (tests/component/stress) built with -fsanitize=thread throughout,
# so every object a stress binary links, the std module's included, is instrumented.
cmake_minimum_required(VERSION 3.24)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deluge_std_manifest.cmake)
project(DelugeTsan)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/compile_cache.cmake)
if(NOT (UNIX AND NOT APPLE))
  message(FATAL_ERROR "the ThreadSanitizer tree is Linux only: its TSan runtime is the toolchain's Linux one")
endif()
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deluge_common_options.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/deps.cmake)
find_package(Threads REQUIRED)
FetchContent_MakeAvailable(etl)
get_filename_component(DELUGE_REPO_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../.. ABSOLUTE)
add_compile_options(-Wno-unknown-warning-option -fsanitize=thread -O1 -g)
add_link_options(-fsanitize=thread)
enable_testing()
# The base tier's modules, built with this tree's flags: deluge.base.numeric.fixed_point, which the plugin types import,
# and the contract the containers and the drum list check their invariants through (a violation aborts the run).
add_subdirectory(${DELUGE_REPO_ROOT}/src/base ${CMAKE_BINARY_DIR}/base EXCLUDE_FROM_ALL)
add_subdirectory(${DELUGE_REPO_ROOT}/tests/component/stress ${CMAKE_BINARY_DIR}/stress)
