# The log round trip's device half: the fixture with device-form records (asm into .deluge.sites), built for 32-bit
# ARM Linux and run under qemu-arm; its frames go to log-round-trip/device.bin for compare.py.
#   cmake -S tests/component/log-round-trip/arm -B build/log-round-trip-arm -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=cmake/arm-linux-clang.cmake
cmake_minimum_required(VERSION 3.27)
set(REPO_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../../..)
include(${REPO_ROOT}/cmake/deluge_std_manifest.cmake)
project(DelugeLogRoundTrip LANGUAGES C CXX)
# The firmware's standards, warnings and import std, as every tree builds src/base with.
include(${REPO_ROOT}/cmake/deluge_common_options.cmake)

set(DELUGE_SITE_RECORDS device CACHE STRING "" FORCE)
set(DELUGE_LOG_HOST_SINK OFF CACHE BOOL "" FORCE)
set(DELUGE_LOG_FLOOR trace CACHE STRING "" FORCE)
add_subdirectory(${REPO_ROOT}/src/base ${CMAKE_BINARY_DIR}/base)

add_executable(log_round_trip_device ../fixture.cpp ../device_main.cpp)
target_link_libraries(log_round_trip_device PRIVATE deluge_base_log)
target_include_directories(log_round_trip_device PRIVATE ${REPO_ROOT}/include)
# lld, as the image links. Not position-independent, as the image is: a movw of a record's
# offset needs an absolute relocation. Dynamic: the cross sysroot has no static libstdc++, and qemu-arm loads from it.
# lld finds the paths the sysroot's libc.so script names (/lib/… or /usr/arm-linux-gnueabihf/lib/…) under its own
# --sysroot, falling back to the path as written.
target_link_options(log_round_trip_device PRIVATE -fuse-ld=lld -no-pie -Wl,--sysroot=${CMAKE_FIND_ROOT_PATH})
# The image's own placement of the records: at 0, unloaded, from offset 16, so no record's id is a reserved site's.
target_link_options(log_round_trip_device PRIVATE -Wl,-T,${REPO_ROOT}/src/platform/device/linker/sites.x)
set_property(TARGET log_round_trip_device APPEND PROPERTY LINK_DEPENDS ${REPO_ROOT}/src/platform/device/linker/sites.x)
target_compile_options(log_round_trip_device PRIVATE -g)

enable_testing()
string(REPLACE ";" "|" emulator "${CMAKE_CROSSCOMPILING_EMULATOR}")
add_test(NAME log_round_trip_device
         COMMAND ${CMAKE_COMMAND} -DPROGRAM=$<TARGET_FILE:log_round_trip_device> "-DEMULATOR=${emulator}"
                 -DOUTPUT=${CMAKE_BINARY_DIR}/log-round-trip/device.bin -P ${REPO_ROOT}/tests/component/log-round-trip/run_to_file.cmake)
