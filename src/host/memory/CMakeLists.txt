# deluge_host_memory: the host's memory service (host_memory.h) over the firmware's platform (platform.h): blocks by
# placement, and the render tier's reservations (a render arena) and block pools. On the plugin contract, the contract
# and the base containers.
add_library(deluge_host_memory STATIC host_memory.cpp render_arena.cpp)
target_include_directories(deluge_host_memory PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../..)
target_compile_features(deluge_host_memory PUBLIC cxx_std_23)
if(DEFINED DELUGE_CXX_STANDARD)
  set_target_properties(deluge_host_memory PROPERTIES CXX_STANDARD ${DELUGE_CXX_STANDARD} CXX_STANDARD_REQUIRED ON
                                                           CXX_EXTENSIONS ON)
endif()
target_link_libraries(deluge_host_memory PUBLIC deluge_plugin_types deluge_plugin deluge_base deluge_base_contract
                                                deluge_base_containers)
# The project's warning set, for its own sources: a consumer's warning policy is its own.
target_compile_options(deluge_host_memory PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_host_memory)
