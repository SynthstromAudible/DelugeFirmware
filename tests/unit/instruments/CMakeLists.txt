# The firmware's instruments, built whole: synths, kits with their drums, audio outputs, their clips, the song, and
# the MIDI input which reaches them. The parameter tests (../parameters) stand a small output in for these; here
# the classes are the firmware's, so what's tested includes how each passes MIDI input on.
#
# Their sources need a host whose pointers are 32 bits wide, as the firmware's are, so this is only built where
# the tests are built 32-bit (see ../../CMakeLists.txt): on Linux, as in CI.
#
# Everything the firmware runs above its hardware is built: the instruments, the song, playback, the MIDI engine, the
# UI and what it draws into. What isn't stands in in the unbuilt_*.cpp files (unbuilt.h): each function with the
# firmware's signature and each variable with its type and the firmware's value.
set(firmware ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/deluge)
file(GLOB_RECURSE instrument_firmware_SOURCES CONFIGURE_DEPENDS ${firmware}/*.cpp ${firmware}/*.c)
# Start-up, the firmware's own allocator, the drivers, the encoders' interrupts, the debug port, and the audio engine,
# which the codec drives: not built.
list(FILTER instrument_firmware_SOURCES EXCLUDE REGEX
  "/src/deluge/(memory|drivers|testing|version)/|/src/deluge/deluge\\.cpp$|/io/debug/|/hid/encoders\\.cpp$|/processing/engines/audio_engine\\.cpp$")
# The card's file system, the firmware's printf and the virtual analog oscillators (src/dsp), built as the firmware
# builds them.
list(APPEND instrument_firmware_SOURCES ${firmware}/../fatfs/ff.c ${firmware}/../fatfs/ffunicode.c
  ${firmware}/../fatfs/fatfs.cpp ${firmware}/../lib/printf.c ${firmware}/../dsp/fixed/osc/analog/part.cpp)
# ARM-only code: the live pitch shifter's NEON.
list(FILTER instrument_firmware_SOURCES EXCLUDE REGEX "/processing/live/live_pitch_shifter_play_head\\.cpp$")

set(instrument_INCLUDES
  ${CMAKE_CURRENT_SOURCE_DIR}/host
  ${CMAKE_CURRENT_SOURCE_DIR}/../parameters
  ${CMAKE_CURRENT_SOURCE_DIR}/../../32bit_unit_tests/mocks
  ${CMAKE_CURRENT_SOURCE_DIR}/../../../src
  ${firmware}
  ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/NE10/inc
  ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/lib
  ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/OSLikeStuff
  ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/fatfs
  ${simde_SOURCE_DIR}/simde)

add_library(InstrumentFirmware STATIC ${instrument_firmware_SOURCES})
target_include_directories(InstrumentFirmware PRIVATE ${instrument_INCLUDES})
# As the firmware is built: its scheduler's code paths (USE_TASK_MANAGER).
target_compile_definitions(InstrumentFirmware PRIVATE IN_UNIT_TESTS=1 USE_TASK_MANAGER CPPUTEST_MEM_LEAK_DETECTION_DISABLED)
# The firmware's own sync helpers, not the unit tests' mocks of what they call.
set_source_files_properties(${firmware}/model/sync.cpp PROPERTIES COMPILE_OPTIONS -UIN_UNIT_TESTS)
# The firmware's own warnings are the firmware build's to report.
target_compile_options(InstrumentFirmware PRIVATE -w -ffunction-sections -fdata-sections)
target_link_libraries(InstrumentFirmware PRIVATE CppUTestExt argon etl::etl)
set_target_properties(InstrumentFirmware PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON C_STANDARD 23)

# The parameter tests' allocator, which here answers the size of a block from an address inside it, as the
# firmware's String::set() asks.
add_executable(InstrumentTests
  RunAllTests.cpp
  instrument_input_tests.cpp
  host_services.cpp
  unbuilt_audio.cpp
  unbuilt_card.cpp
  unbuilt_drivers.cpp
  unbuilt_dsp.cpp
  unbuilt_memory.cpp
  unbuilt_scheduler.cpp
  unbuilt_startup.cpp
  ../parameters/mocks/memory.cpp)
target_include_directories(InstrumentTests PRIVATE ${instrument_INCLUDES})
target_compile_definitions(InstrumentTests PRIVATE
  IN_UNIT_TESTS=1 CPPUTEST_MEM_LEAK_DETECTION_DISABLED TEST_ALLOCATOR_SIZES_INTERIOR_ADDRESSES=1
  TEST_BUILDS_WHOLE_FIRMWARE=1)
target_compile_options(InstrumentTests PRIVATE -ffunction-sections -fdata-sections)
target_link_libraries(InstrumentTests PRIVATE InstrumentFirmware CppUTestExt argon etl::etl)
target_link_options(InstrumentTests PRIVATE -Wl,--gc-sections)
set_target_properties(InstrumentTests PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
add_test(NAME InstrumentTests COMMAND InstrumentTests)
set_tests_properties(InstrumentTests PROPERTIES LABELS "instruments" TIMEOUT 60)
