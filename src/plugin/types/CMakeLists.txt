# deluge_plugin_types: the data-only types of the host–plugin contract. Header-only, over the standard library and
# deluge.base.numeric.fixed_point (a menu number is a Q31 word times its steps); scripts/check_layers.py (its library in
# scripts/layers.toml) enforces that.
add_library(deluge_plugin_types INTERFACE)
target_include_directories(deluge_plugin_types INTERFACE ${CMAKE_CURRENT_LIST_DIR}/../..)
target_compile_features(deluge_plugin_types INTERFACE cxx_std_23)
target_link_libraries(deluge_plugin_types INTERFACE deluge_base_numeric deluge_base_text)
