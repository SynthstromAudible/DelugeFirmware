# deluge_host_params: the rows of the runtime's param collections, by kind and index (rows.h). On the Deluge
# instrument's public params and the global effectable's table.
add_library(deluge_host_params INTERFACE)
target_include_directories(deluge_host_params INTERFACE ${CMAKE_CURRENT_LIST_DIR}/../..)
target_compile_features(deluge_host_params INTERFACE cxx_std_23)
target_link_libraries(deluge_host_params INTERFACE deluge_instruments_classic_public deluge_host_chains
                      deluge_plugin_types)
