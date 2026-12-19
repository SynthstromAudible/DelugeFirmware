# A probe for cmake/deluge_link_closure.cmake (scripts/tasks/test_link_closure.py configures it): three static
# libraries, an OBJECT root, an INTERFACE hop, an imported archive and a plain system library, which the closure must
# order, unwrap and skip as the real trees need.
cmake_minimum_required(VERSION 3.24)
project(LinkClosureProbe C)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/deluge_link_closure.cmake)
file(WRITE ${CMAKE_BINARY_DIR}/x.c "int x(void) { return 0; }\n")
add_library(c STATIC ${CMAKE_BINARY_DIR}/x.c)
add_library(b STATIC ${CMAKE_BINARY_DIR}/x.c)
target_link_libraries(b PUBLIC c m)
add_library(hop INTERFACE)
target_link_libraries(hop INTERFACE b)
add_library(imported STATIC IMPORTED)
set_target_properties(imported PROPERTIES IMPORTED_LOCATION ${CMAKE_BINARY_DIR}/libimported.a)
add_library(a STATIC ${CMAKE_BINARY_DIR}/x.c)
target_link_libraries(a PRIVATE hop imported)
add_library(root OBJECT ${CMAKE_BINARY_DIR}/x.c)
target_link_libraries(root PUBLIC a)
deluge_link_closure(probe ROOTS root)
