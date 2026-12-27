# deluge_host_memory: the host's render-tier memory over the firmware's platform (platform.h): the render arena, whose
# regions the render takes variable-size blocks from. On the plugin types and the contract.
add_library(deluge_host_memory STATIC render_arena.cpp)
target_include_directories(deluge_host_memory PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../..)
target_compile_features(deluge_host_memory PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_host_memory PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                           CXX_EXTENSIONS ON)
endif()
target_link_libraries(deluge_host_memory PUBLIC deluge_plugin_types deluge_plugin deluge_base deluge_base_contract)
target_compile_options(deluge_host_memory PUBLIC ${DELUGE_COMMON_COMPILE_OPTIONS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_host_memory)
