# The firmware's instruments: synths, kits with their drums, audio outputs, their clips, the song, and the MIDI input
# which reaches them, built on the firmware above its hardware (../firmware). The classes are the firmware's, so what's
# tested includes how each passes MIDI input on.
add_executable(InstrumentTests
  RunAllTests.cpp
  arp_freeze_tests.cpp
  arranger_view_tests.cpp
  automation_editor.cpp
  automation_region_tests.cpp
  automation_view_tests.cpp
  freeze_tests.cpp
  gesture_tests.cpp
  menu_hierarchy_tests.cpp
  instrument_input_tests.cpp
  knob_value_tests.cpp
  note_recording_tests.cpp
  oled_popup_tests.cpp
  panel.cpp
  song_files.cpp
  song_round_trip_tests.cpp
  warper_controls_tests.cpp
  odd_meter_grid_tests.cpp)
target_compile_options(InstrumentTests PRIVATE -ffunction-sections -fdata-sections)
target_link_libraries(InstrumentTests PRIVATE FirmwareHost)
# The values the value tests check against, recorded from the firmware (recording.h). Re-record a deliberate change by
# running the tests with DELUGE_RECORD=1.
target_compile_definitions(InstrumentTests PRIVATE RECORDED_DIR="${CMAKE_CURRENT_LIST_DIR}/recorded")
target_link_options(InstrumentTests PRIVATE -Wl,--gc-sections)
set_target_properties(InstrumentTests PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
add_test(NAME InstrumentTests COMMAND InstrumentTests)
set_tests_properties(InstrumentTests PROPERTIES LABELS "instruments" TIMEOUT 60)

# The gesture tests driven by libFuzzer (FUZZING.md): built only with DELUGE_FUZZ, as it needs clang and libFuzzer.
if (DELUGE_FUZZ)
  add_executable(GestureFuzzer
    gesture_fuzzer.cpp
    fuzz_symbolizer.cpp
    automation_editor.cpp
    gesture_tests.cpp
    panel.cpp
    song_files.cpp)
  target_compile_options(GestureFuzzer PRIVATE -ffunction-sections -fdata-sections)
  target_compile_definitions(GestureFuzzer PRIVATE RECORDED_DIR="${CMAKE_CURRENT_LIST_DIR}/recorded")
  if (DELUGE_FUZZ_RUNTIME)
    target_link_libraries(GestureFuzzer PRIVATE FirmwareHost ${DELUGE_FUZZ_RUNTIME} pthread)
  else ()
    target_link_libraries(GestureFuzzer PRIVATE FirmwareHost)
    target_link_options(GestureFuzzer PRIVATE -fsanitize=fuzzer)
  endif ()
  target_link_options(GestureFuzzer PRIVATE -Wl,--gc-sections)
  set_target_properties(GestureFuzzer PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)

  # A parameter's automation edited straight through its model stack (FUZZING.md).
  add_executable(ModelStackFuzzer model_stack_fuzzer.cpp fuzz_symbolizer.cpp automation_editor.cpp song_files.cpp)
  target_compile_options(ModelStackFuzzer PRIVATE -ffunction-sections -fdata-sections)
  target_compile_definitions(ModelStackFuzzer PRIVATE RECORDED_DIR="${CMAKE_CURRENT_LIST_DIR}/recorded")
  if (DELUGE_FUZZ_RUNTIME)
    target_link_libraries(ModelStackFuzzer PRIVATE FirmwareHost ${DELUGE_FUZZ_RUNTIME} pthread)
  else ()
    target_link_libraries(ModelStackFuzzer PRIVATE FirmwareHost)
    target_link_options(ModelStackFuzzer PRIVATE -fsanitize=fuzzer)
  endif ()
  target_link_options(ModelStackFuzzer PRIVATE -Wl,--gc-sections)
  set_target_properties(ModelStackFuzzer PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
endif ()
