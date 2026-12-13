# The firmware above its hardware, which the instrument and parameter tests build on: the instruments, the song,
# playback, the MIDI engine, the UI and what it draws into, built whole. What isn't built, the start-up, the drivers
# and the audio engine the codec drives, stands in in the unbuilt_*.cpp files (unbuilt.h): each function with the
# firmware's signature and each variable with its type and the firmware's value.
#
# Its sources need a host whose pointers are 32 bits wide, as the firmware's are, so this is only built where the
# tests are built 32-bit (see ../../CMakeLists.txt): on Linux, as in CI.
set(firmware ${CMAKE_CURRENT_SOURCE_DIR}/../../../src/deluge)
file(GLOB_RECURSE firmware_SOURCES CONFIGURE_DEPENDS ${firmware}/*.cpp ${firmware}/*.c)
# Start-up, the firmware's own allocator, the drivers, the encoders' interrupts, the debug port, and the audio engine,
# which the codec drives: not built.
list(FILTER firmware_SOURCES EXCLUDE REGEX
  "/src/deluge/(memory|drivers|testing|version)/|/src/deluge/deluge\\.cpp$|/io/debug/|/hid/encoders\\.cpp$|/processing/engines/audio_engine\\.cpp$")
# The card's file system, the firmware's printf and the virtual analog oscillators (src/dsp), built as the firmware
# builds them.
list(APPEND firmware_SOURCES ${firmware}/../fatfs/ff.c ${firmware}/../fatfs/ffunicode.c
  ${firmware}/../fatfs/fatfs.cpp ${firmware}/../lib/printf.c ${firmware}/../dsp/fixed/osc/analog/part.cpp)
# ARM-only code: the live pitch shifter's NEON.
list(FILTER firmware_SOURCES EXCLUDE REGEX "/processing/live/live_pitch_shifter_play_head\\.cpp$")

# The firmware's version, as its build gives it (project() in ../../../CMakeLists.txt): a song is saved with it, and a
# load converts a file from older firmware by it. The headers and strings are the firmware's own templates, filled as a
# release build fills them.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/../../../CMakeLists.txt deluge_version REGEX "^ *VERSION [0-9]+\\.[0-9]+\\.[0-9]+")
string(REGEX MATCH "([0-9]+)\\.([0-9]+)\\.([0-9]+)" PROJECT_VERSION "${deluge_version}")
set(PROJECT_VERSION_MAJOR ${CMAKE_MATCH_1})
set(PROJECT_VERSION_MINOR ${CMAKE_MATCH_2})
set(PROJECT_VERSION_PATCH ${CMAKE_MATCH_3})
set(BUILD_VERSION_STRING "c${PROJECT_VERSION}")
set(BUILD_VERSION_STRING_SHORT "c${PROJECT_VERSION}")
set(GIT_COMMIT_SHORT "host")
set(firmware_version ${CMAKE_CURRENT_BINARY_DIR}/version)
configure_file(${firmware}/util/firmware_version.h.in ${firmware_version}/util/firmware_version.h @ONLY)
configure_file(${firmware}/version/version.h.in ${firmware_version}/version.h @ONLY)
configure_file(${firmware}/version/version.cpp.in ${firmware_version}/version.cpp @ONLY)

set(firmware_INCLUDES
  ${firmware_version}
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

add_library(HostedFirmware STATIC ${firmware_SOURCES})
target_include_directories(HostedFirmware PRIVATE ${firmware_INCLUDES})
# As the firmware is built: its scheduler's code paths (USE_TASK_MANAGER).
target_compile_definitions(HostedFirmware PRIVATE IN_UNIT_TESTS=1 USE_TASK_MANAGER CPPUTEST_MEM_LEAK_DETECTION_DISABLED)
# The firmware's own sync helpers, not the unit tests' mocks of what they call.
set_source_files_properties(${firmware}/model/sync.cpp PROPERTIES COMPILE_OPTIONS -UIN_UNIT_TESTS)
# The firmware's own warnings are the firmware build's to report.
target_compile_options(HostedFirmware PRIVATE -w -ffunction-sections -fdata-sections)
target_link_libraries(HostedFirmware PRIVATE CppUTestExt argon etl::etl)
set_target_properties(HostedFirmware PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON C_STANDARD 23)
# The fuzzers measure which edges between the firmware's basic blocks an input reaches, and which values it compares,
# so the firmware's code, and only it, is instrumented (../instruments/FUZZING.md).
if(DELUGE_FUZZ)
  target_compile_options(HostedFirmware PRIVATE -fsanitize-coverage=inline-8bit-counters,pc-table,trace-cmp)
  # A local read before it's set is undefined, and clang, unlike the gcc the firmware is built with, uses that, e.g.
  # dropping the null check before InstrumentClip::getNoteRowId() where noteRowId is left unset for a missing row
  # (E380). Zeroing them keeps the fuzzers to what the firmware does on the device.
  target_compile_options(HostedFirmware PRIVATE -ftrivial-auto-var-init=zero)
endif()

# Builds the firmware with PARAMETER_RESOLVED_VERIFY, which checks every resolved render read against the parameter's
# layers. The parameter tests then fail if any read mismatched.
option(PARAMETER_TESTS_RESOLVED_VERIFY "Check every resolved render read in the tests built on the firmware" OFF)
if(PARAMETER_TESTS_RESOLVED_VERIFY)
  target_compile_definitions(HostedFirmware PUBLIC PARAMETER_RESOLVED_VERIFY)
endif()

# What the tests give the firmware in place of its hardware and start-up, linked into each test executable as objects
# the firmware library's references resolve to: the stand-ins, the display, and the parameter tests' allocator.
add_library(FirmwareHost OBJECT
  host_services.cpp
  unbuilt_audio.cpp
  unbuilt_card.cpp
  unbuilt_drivers.cpp
  unbuilt_dsp.cpp
  unbuilt_memory.cpp
  unbuilt_scheduler.cpp
  unbuilt_startup.cpp
  ${firmware_version}/version.cpp
  ../parameters/mocks/memory.cpp)
target_include_directories(FirmwareHost PUBLIC ${firmware_INCLUDES})
# What the tests share in this directory: their leak checks, and what they set and read of the firmware.
target_include_directories(FirmwareHost PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(FirmwareHost PUBLIC IN_UNIT_TESTS=1 CPPUTEST_MEM_LEAK_DETECTION_DISABLED)
target_compile_options(FirmwareHost PRIVATE -ffunction-sections -fdata-sections)
target_link_libraries(FirmwareHost PUBLIC HostedFirmware CppUTestExt argon etl::etl)
set_target_properties(FirmwareHost PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON)
