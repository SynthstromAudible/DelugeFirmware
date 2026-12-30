# The modern instrument (deluge-modern.clap) and the slot kinds (deluge-fx.clap) as desktop CLAP plugins: the same
# libraries the test trees build, at the host's native word size and position-independent, behind the CLAP adapter
# (src/plugin/clap/make_plugin.h).
#
#     cmake -S tools/clap -B build-clap && cmake --build build-clap
#     clap-validator validate build-clap/deluge-modern.clap
cmake_minimum_required(VERSION 3.24)
project(DelugeModernClap C CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/compile_cache.cmake)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-O2 -g)

# The test trees' library setup (tests/support/cmake): the DSP, synth, plugin and modern instrument libraries, at the
# host tree's settings and this project's (native, position-independent) flags.
set(DELUGE_TEST_TREE host)
include(${CMAKE_CURRENT_LIST_DIR}/../../tests/support/cmake/specs.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../tests/support/cmake/libs.cmake)

add_library(deluge-modern MODULE ${CMAKE_CURRENT_LIST_DIR}/modern_instrument_entry.cpp)
target_link_libraries(deluge-modern PRIVATE deluge_instruments_modern deluge_resources)
deluge_test_neon(deluge-modern)
set_target_properties(deluge-modern PROPERTIES PREFIX "" SUFFIX ".clap" CXX_STANDARD ${DELUGE_CXX_STANDARD}
                                               CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)

# The slot kinds as one desktop CLAP effect bundle (deluge-fx.clap): every kind of src/effects/kinds behind the same
# adapter.
#
#     clap-validator validate build-clap/deluge-fx.clap
add_library(deluge-fx MODULE ${CMAKE_CURRENT_LIST_DIR}/fx_entry.cpp)
target_link_libraries(deluge-fx PRIVATE deluge_effects)
deluge_test_neon(deluge-fx)
set_target_properties(deluge-fx PROPERTIES PREFIX "" SUFFIX ".clap" CXX_STANDARD ${DELUGE_CXX_STANDARD}
                                           CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
