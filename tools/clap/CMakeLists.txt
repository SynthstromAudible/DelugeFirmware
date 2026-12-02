# The float instrument as a desktop CLAP plugin (deluge-float.clap): the same libraries the test trees build, at the
# host's native word size and position-independent, behind the CLAP adapter (src/plugin/clap/make_plugin.h).
#
#     cmake -S tools/clap -B build-clap && cmake --build build-clap
#     clap-validator validate build-clap/deluge-float.clap
cmake_minimum_required(VERSION 3.24)
project(DelugeFloatClap C CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/ccache.cmake)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-O2 -g)

# The test trees' library setup (tests/support/cmake): the DSP, synth, plugin and float instrument libraries.
# The host tree's library setup, at this project's (native, position-independent) flags.
set(DELUGE_TEST_TREE host)
include(${CMAKE_CURRENT_LIST_DIR}/../../tests/support/cmake/specs.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../tests/support/cmake/libs.cmake)

add_library(deluge-float MODULE ${CMAKE_CURRENT_LIST_DIR}/float_instrument_entry.cpp)
target_link_libraries(deluge-float PRIVATE deluge_instruments_float)
deluge_test_neon(deluge-float)
set_target_properties(deluge-float PROPERTIES PREFIX "" SUFFIX ".clap" CXX_STANDARD ${DELUGE_CXX_STANDARD}
                                              CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
