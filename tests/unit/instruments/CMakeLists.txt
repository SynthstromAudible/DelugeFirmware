# The firmware's instruments: synths, kits with their drums, audio outputs, their clips, the song, and the MIDI input
# which reaches them, built on the firmware above its hardware (../firmware). The classes are the firmware's, so what's
# tested includes how each passes MIDI input on.
add_executable(InstrumentTests
  RunAllTests.cpp
  arp_freeze_tests.cpp
  arp_param_tests.cpp
  arp_note_off_tests.cpp
  arranger_view_tests.cpp
  automation_editor.cpp
  automation_region_tests.cpp
  automation_view_tests.cpp
  dx7_patch_limits_tests.cpp
  dx7_vibrato_tests.cpp
  menu_hierarchy_tests.cpp
  midi_follow_tests.cpp
  mod_fx_level_tests.cpp
  instrument_input_tests.cpp
  knob_value_tests.cpp
  note_recording_tests.cpp
  patcher_tests.cpp
  oled_popup_tests.cpp
  param_contents.cpp
  song_files.cpp
  song_round_trip_tests.cpp
  sound_render_tests.cpp
  specific_midi_device_tests.cpp
  voice_note_off_tests.cpp
  warper_controls_tests.cpp
  new_synth_type_tests.cpp
  warble_load_tests.cpp
  odd_meter_grid_tests.cpp
  param_collection_tests.cpp
  preset_file_tests.cpp)
target_compile_options(InstrumentTests PRIVATE -ffunction-sections -fdata-sections)
target_link_libraries(InstrumentTests PRIVATE FirmwareHost)
# The values the value tests check against, recorded from the firmware (recording.h). Re-record a deliberate change by
# running the tests with DELUGE_RECORD=1.
target_compile_definitions(InstrumentTests PRIVATE RECORDED_DIR="${CMAKE_CURRENT_LIST_DIR}/recorded"
                           OLD_FILES_DIR="${CMAKE_CURRENT_LIST_DIR}/old_files")
target_link_options(InstrumentTests PRIVATE -Wl,--gc-sections)
set_target_properties(InstrumentTests PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
add_test(NAME InstrumentTests COMMAND InstrumentTests)
set_tests_properties(InstrumentTests PROPERTIES LABELS "instruments" TIMEOUT 60)
