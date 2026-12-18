# The parameter code, tested on the firmware above its hardware (../firmware): its outputs, clips, song, action
# logger and UI are the firmware's, so these need the 32-bit host it's built for.
add_executable(ParameterTests
  RunAllTests.cpp
  dropped_cable_read_tests.cpp
  param_manager_tests.cpp
  string_tests.cpp
  auto_param_tests.cpp
  midi_param_tests.cpp
  parameter_io_tests.cpp
  parameter_save_tests.cpp
  track_link_tests.cpp
  parameter_control_value_tests.cpp
  param_render_values_tests.cpp
  physical_memory_tests.cpp
  physical_pool_tests.cpp
  ../../32bit_unit_tests/container/lazy_param_node_vector.cpp)
target_include_directories(ParameterTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(ParameterTests PRIVATE -ffunction-sections -fdata-sections)
target_link_libraries(ParameterTests PRIVATE FirmwareHost)
target_link_options(ParameterTests PRIVATE -Wl,--gc-sections)
set_target_properties(ParameterTests PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
add_test(NAME ParameterTests COMMAND ParameterTests)
set_tests_properties(ParameterTests PROPERTIES LABELS "parameters" TIMEOUT 60)

# Give clang-tidy an explicit C++ command for the adapter header too, instead of
# letting it infer firmware flags or a header/precompiled-header language mode.
add_library(parameter_test_headers OBJECT mocks/memory.h)
set_source_files_properties(mocks/memory.h PROPERTIES LANGUAGE CXX)
target_compile_features(parameter_test_headers PRIVATE cxx_std_23)
