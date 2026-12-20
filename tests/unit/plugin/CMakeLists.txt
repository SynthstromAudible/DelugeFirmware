# Specs for src/plugin/: the types layer (src/plugin/types) and the plugin API.
deluge_specs_driver(plugin_specs TREES host arm LIBRARIES deluge_plugin)

# The all-words mapping sweep (param_mapping_sweep.cpp): every stored word through each mapping kind against the
# reference arithmetic, under UBSan with any finding fatal. Labelled nightly, which the unit gate leaves out: the
# param-mapping-sweep gate runs it.
if(DELUGE_TEST_TREE STREQUAL "host")
  add_executable(param_mapping_sweep param_mapping_sweep.cpp)
  target_include_directories(param_mapping_sweep PRIVATE ${DELUGE_REPO_ROOT}/src ${CMAKE_CURRENT_LIST_DIR})
  target_link_libraries(param_mapping_sweep PRIVATE deluge_plugin_types)
  target_compile_options(param_mapping_sweep PRIVATE -O2 -fsanitize=undefined -fno-sanitize-recover=undefined)
  target_link_options(param_mapping_sweep PRIVATE -fsanitize=undefined)
  add_test(NAME param_mapping_sweep COMMAND param_mapping_sweep)
  set_tests_properties(param_mapping_sweep PROPERTIES LABELS nightly)
endif()
