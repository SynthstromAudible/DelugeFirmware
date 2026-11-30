add_executable(ParameterTests
  RunAllTests.cpp
  param_manager_tests.cpp
  auto_param_tests.cpp
  midi_param_tests.cpp
  parameter_io_tests.cpp
  parameter_save_tests.cpp
  track_link_tests.cpp
  ../../../src/deluge/model/output_track_link.cpp
  ../../../src/deluge/model/output_preset.cpp
  ../../../src/deluge/processing/sound/sound_template.cpp
  ../../../src/deluge/model/song/clip_iterators.cpp
  parameter_control_value_tests.cpp
  param_render_values_tests.cpp
  ../../32bit_unit_tests/container/lazy_param_node_vector.cpp
  mocks/memory.cpp
  mocks/firmware.cpp
  mocks/file_reader.cpp
  mocks/file_writer.cpp
  mocks/firmware_services.cpp
  mocks/ui_objects.cpp
  mocks/track_link_firmware.cpp
  mocks/midi_input_services.cpp
  ../../../src/deluge/model/clip/clip_array.cpp
  ../../../src/deluge/model/clip/clip_instance_vector.cpp
  ../../../src/deluge/model/timeline_counter.cpp
  ../../../src/deluge/model/consequence/consequence.cpp
  ../../../src/deluge/model/action/action.cpp
  ../../../src/deluge/model/action/action_logger.cpp
  ../../../src/deluge/model/model_stack.cpp
  ../../../src/deluge/model/clip/clip.cpp
  ../../../src/deluge/model/output.cpp
  ../../../src/deluge/model/action/action_clip_state.cpp
  ../../../src/deluge/model/consequence/consequence_param_change.cpp
  ../../../src/deluge/model/consequence/consequence_clip_length.cpp
  ../../../src/deluge/model/mod_controllable/mod_controllable_audio_presets.cpp
  ../../../src/deluge/model/mod_controllable/mod_controllable_audio_midi.cpp
  ../../../src/deluge/playback/parameter_input.cpp
  ../../../src/deluge/playback/learned_commands.cpp
  ../../../src/deluge/io/midi/midi_takeover.cpp
  ../../../src/deluge/io/midi/midi_follow.cpp
  ../../../src/deluge/io/midi/learned_midi.cpp
  ../../../src/deluge/io/midi/midi_device.cpp
  ../../../src/deluge/model/scale/musical_key.cpp
  ../../../src/deluge/model/global_effectable/global_effectable_for_song.cpp
  ../../../src/deluge/util/container/array/resizeable_pointer_array.cpp
  ../../../src/deluge/dsp/compressor/rms_feedback.cpp
  ../../../src/deluge/dsp/delay/delay_buffer.cpp
  ../../../src/deluge/dsp/delay/delay.cpp
  ../../../src/deluge/model/mod_controllable/mod_controllable.cpp
  ../../../src/deluge/storage/JsonDeserializer.cpp
  ../../../src/deluge/storage/Deserializer.cpp
  ../../../src/deluge/storage/JSONSerializer.cpp
  ../../../src/deluge/storage/Serializer.cpp
  ../../../src/deluge/util/format_integer.c
  ../../../src/deluge/util/d_string.cpp
  ../../../src/deluge/util/firmware_version.cpp
  ../../../src/deluge/util/semver.cpp
  ../../../src/deluge/util/container/list/bidirectional_linked_list.cpp
  ../../../src/deluge/util/container/array/ordered_resizeable_array_with_multi_word_key.cpp
  ../../../src/deluge/modulation/params/param_manager.cpp
  ../../../src/deluge/modulation/params/param_collection.cpp
  ../../../src/deluge/modulation/params/param.cpp
  ../../../src/deluge/modulation/params/param_set.cpp
  ../../../src/deluge/modulation/patch/patch_cable_set.cpp
  ../../../src/deluge/modulation/patch/patch_cable.cpp
  ../../../src/deluge/modulation/midi/midi_param_collection.cpp
  ../../../src/deluge/modulation/midi/midi_param_vector.cpp
  ../../../src/deluge/modulation/midi/midi_param.cpp
  ../../../src/deluge/util/d_stringbuf.cpp
  ../../../src/deluge/util/algorithm/quick_sorter.cpp
  ../../../src/deluge/modulation/automation/auto_param.cpp
  ../../../src/deluge/modulation/automation/auto_param_value.cpp
  ../../../src/deluge/modulation/automation/auto_param_storage.cpp
  ../../../src/deluge/modulation/params/param_node_vector.cpp
  ../../../src/deluge/modulation/params/param_value.cpp
  ../../../src/deluge/modulation/params/param_control_value.cpp
  ../../../src/deluge/util/container/array/resizeable_array.cpp
  ../../../src/deluge/util/container/array/ordered_resizeable_array.cpp
)
target_compile_features(ParameterTests PRIVATE cxx_std_23)
target_compile_definitions(ParameterTests PRIVATE IN_UNIT_TESTS=1 CPPUTEST_MEM_LEAK_DETECTION_DISABLED)

# Builds the firmware sources with PARAMETER_RESOLVED_VERIFY, which checks every resolved render read against the
# parameter's layers. The run then fails if any read mismatched.
option(PARAMETER_TESTS_RESOLVED_VERIFY "Check every resolved render read in the parameter tests" OFF)
if(PARAMETER_TESTS_RESOLVED_VERIFY)
  target_compile_definitions(ParameterTests PRIVATE PARAMETER_RESOLVED_VERIFY)
endif()
target_include_directories(ParameterTests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/mocks/clip_iterators
  ../../32bit_unit_tests/mocks
  ../../../src ../../../src/deluge ../../../src/NE10/inc ../../../src/lib
  ${simde_SOURCE_DIR}/simde)
target_link_libraries(ParameterTests PRIVATE CppUTestExt argon etl::etl)
add_test(NAME ParameterTests COMMAND ParameterTests)
set_tests_properties(ParameterTests PROPERTIES LABELS "parameters" TIMEOUT 30)

# Drop unrelated firmware entry points; virtual collection methods remain linked.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(ParameterTests PRIVATE -ffunction-sections -fdata-sections)
  if(APPLE)
    target_link_options(ParameterTests PRIVATE -Wl,-dead_strip)
  else()
    target_link_options(ParameterTests PRIVATE -Wl,--gc-sections)
  endif()
endif()

# Give clang-tidy an explicit C++ command for the adapter header too, instead of
# letting it infer firmware flags or a header/precompiled-header language mode.
add_library(parameter_test_headers OBJECT mocks/memory.h)
set_source_files_properties(mocks/memory.h PROPERTIES LANGUAGE CXX)
target_compile_features(parameter_test_headers PRIVATE cxx_std_23)

# The XML writer includes the firmware build's generated version header.
set_property(SOURCE ../../../src/deluge/storage/Serializer.cpp APPEND PROPERTY
  INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/mocks/xml_writer")

# UBSan's vptr check needs the typeinfo of classes whose sources these tests don't build. See the file's comment.
# Configure with -DPARAMETER_TESTS_VPTR_TYPEINFO=ON for a build with -fsanitize=undefined or -fsanitize=vptr.
option(PARAMETER_TESTS_VPTR_TYPEINFO "Emit typeinfo for unlinked firmware classes, for UBSan's vptr check" OFF)
if(PARAMETER_TESTS_VPTR_TYPEINFO)
  target_sources(ParameterTests PRIVATE mocks/sanitizer_typeinfo.cpp)
  # The UI placeholders then carry a vptr naming their class.
  set_source_files_properties(mocks/ui_objects.cpp PROPERTIES COMPILE_DEFINITIONS PARAMETER_TESTS_VPTR_TYPEINFO)
  # It holds no logic to check, and an instrumented copy would keep the unlinked classes' vtables.
  set_source_files_properties(mocks/sanitizer_typeinfo.cpp PROPERTIES COMPILE_OPTIONS "-fno-sanitize=all")
endif()
