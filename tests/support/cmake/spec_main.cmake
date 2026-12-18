# deluge_spec_main: the entry point every spec file's DELUGE_SPEC forwards to (tests/support/spec_main.h), compiled
# once per build rather than in every spec. Include after CppSpec is made available, before any sanitizer options,
# like CppSpec itself.
include_guard(GLOBAL)
if(NOT TARGET deluge_spec_main)
  add_library(deluge_spec_main STATIC ${CMAKE_CURRENT_LIST_DIR}/../spec_main.cpp)
  target_include_directories(deluge_spec_main PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../..)
  target_link_libraries(deluge_spec_main PUBLIC c++spec)
  set_target_properties(deluge_spec_main PROPERTIES CXX_STANDARD 26 CXX_STANDARD_REQUIRED YES)
endif()
