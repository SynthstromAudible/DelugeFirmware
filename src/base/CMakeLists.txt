# deluge_base — the base tier.
#
# Cross-cutting, dependency-free primitives usable by the application, the BSP and
# the HAL alike: pure number formatting, board timer-count math, and (header-only)
# the panic contract. It depends on nothing but libc and the HAL-free
# board_config.h, so it sits at the bottom of the stack
#   app -> BSP/libdeluge -> HAL -> base
# and the layers above reach *down* into it (never the reverse). Its headers live
# under src/base and resolve via the universal `-I src` path, so even
# vendored code and the everywhere-included definitions.h can use them.
add_library(deluge_base STATIC
    string_format.c
    timer_count.c
)

target_include_directories(deluge_base PUBLIC ${SHARED_INCLUDE})

# deluge_base_modules — the base tier's C++ modules: deluge.base.bits (bit and shift helpers), deluge.base.fixed_point
# (the fixed-point formats and their operations), deluge.base.concurrency.* (the render's publication, retirement and
# event lane) and, through deluge_base_contract, deluge.base.contract. Separate from deluge_base, which is C and
# reaches the BSP and HAL.
add_library(deluge_base_modules STATIC)
target_sources(deluge_base_modules PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    bits.cppm
    concurrency/publication.cppm
    concurrency/retire_list.cppm
    concurrency/snapshot_domain.cppm
    concurrency/spsc_ring.cppm
    containers/segmented_vector.cppm
    fixed_point.cppm
)
target_compile_features(deluge_base_modules PUBLIC cxx_std_23)
# deluge.base.fixed_point includes the base headers it is written over (base/divide.h, base/high_word_asm.h).
target_include_directories(deluge_base_modules PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)

# deluge_base_site — deluge.base.site: format text as a type ("…"_f), the format grammar, argument encoding and the
# call-site record a trace frame names. Under deluge.base.log and deluge.base.contract.
add_library(deluge_base_site STATIC)
target_sources(deluge_base_site PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    site.cppm
    site/assembly.cppm
    site/channel_hash.cppm
    site/encode.cppm
    site/record.cppm
    site/text.cppm
)
# The record is the renderer's C struct (deluge_base_events.h), whose header includes libdeluge/abi.h.
target_include_directories(deluge_base_site PUBLIC ${CMAKE_CURRENT_LIST_DIR}/events/include
    ${CMAKE_CURRENT_LIST_DIR}/../../include)
target_compile_features(deluge_base_site PUBLIC cxx_std_23)
# Where a site's record lives: host (a static record per site; its address is the id) or device (asm in the call site
# writes it into the unloaded .deluge.sites; its offset is the id). The device image sets device.
set(DELUGE_SITE_RECORDS host CACHE STRING "Call-site record form: host or device")
set_property(CACHE DELUGE_SITE_RECORDS PROPERTY STRINGS host device)
if(NOT DELUGE_SITE_RECORDS MATCHES "^(host|device)$")
  message(FATAL_ERROR "DELUGE_SITE_RECORDS is '${DELUGE_SITE_RECORDS}': host or device")
endif()
target_compile_definitions(deluge_base_site PUBLIC
  DELUGE_SITE_DEVICE_RECORDS=$<STREQUAL:${DELUGE_SITE_RECORDS},device>)

add_subdirectory(notify)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_base)
deluge_library_warnings(deluge_base_modules)
deluge_library_warnings(deluge_base_site)

# deluge_base_log — deluge.base.log: channels, the compile-time floor, the runtime level, and (host builds) the event
# stream's sink: captures, stderr and DELUGE_LOG. The device image turns DELUGE_LOG_HOST_SINK off: its platform
# implements libdeluge/trace.h.
set(DELUGE_LOG_FLOOR "" CACHE STRING
    "The lowest log level compiled in: trace, debug, info, warn, error or off (empty: off in Release; otherwise debug on the device, trace on a host)")
option(DELUGE_LOG_HOST_SINK "Build the host event sink (captures, stderr, DELUGE_LOG) into deluge_base_log" ON)
add_library(deluge_base_log STATIC)
target_sources(deluge_base_log PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    log.cppm
    log/capture.cppm
    log/channel.cppm
)
target_link_libraries(deluge_base_log PUBLIC deluge_base_site)
target_compile_features(deluge_base_log PUBLIC cxx_std_23)
set(_deluge_log_levels trace debug info warn error off)
# Compared as a string: `off` is one of CMake's false constants, so a plain if() would read it as unset.
if(NOT DELUGE_LOG_FLOOR STREQUAL "")
  list(FIND _deluge_log_levels "${DELUGE_LOG_FLOOR}" _deluge_log_floor)
  if(_deluge_log_floor EQUAL -1)
    message(FATAL_ERROR "DELUGE_LOG_FLOOR=${DELUGE_LOG_FLOOR}: use one of ${_deluge_log_levels}")
  endif()
  target_compile_definitions(deluge_base_log PUBLIC DELUGE_LOG_FLOOR=${_deluge_log_floor})
elseif(NOT DELUGE_LOG_HOST_SINK)
  # The device image: its platform is the sink.
  target_compile_definitions(deluge_base_log PUBLIC DELUGE_LOG_FLOOR=$<IF:$<CONFIG:Release>,5,1>)
else()
  # A host (x86, or ARM under qemu) has the room: every level is compiled in, so DELUGE_LOG and a capture's trace spans reach them all. The
  # runtime levels still start at debug.
  target_compile_definitions(deluge_base_log PUBLIC DELUGE_LOG_FLOOR=$<IF:$<CONFIG:Release>,5,0>)
endif()
if(DELUGE_LOG_HOST_SINK)
  target_sources(deluge_base_log PRIVATE log/host_sink.cpp)
  # The renderer: the host test tree's spec umbrella, or (an empty interface) the host app's Rust link.
  target_link_libraries(deluge_base_log PUBLIC deluge_events_c)
else()
  target_sources(deluge_base_log PRIVATE log/no_sink.cpp)
endif()
deluge_library_warnings(deluge_base_log)

# deluge_base_profile — deluge.base.profile: synchronous spans and counter samples on a log channel at trace, and stats
# the platform reports (deluge_base_events.h's DelugeStat; in .deluge.stats on the device). The host sink keeps them
# in captures and the stats in its list; the device's platform stamps a span's context and reports the stats.
add_library(deluge_base_profile STATIC)
target_sources(deluge_base_profile PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    profile.cppm
    profile/stat.cppm
)
target_link_libraries(deluge_base_profile PUBLIC deluge_base_log)
target_compile_features(deluge_base_profile PUBLIC cxx_std_23)
deluge_library_warnings(deluge_base_profile)

# deluge_base_contract — deluge.base.contract: expects, ensures, check, fail and audit, and the violation path
# (deluge_base_contract.h). Host builds (DELUGE_LOG_HOST_SINK) render a violation and abort, or throw it to a spec;
# the device image writes its frame, runs the halt hook and halts. Each writes the call chain after it (backtrace.cpp).
option(DELUGE_CONTRACT_AUDIT_DEVICE "Compile contract::audit checks into RelWithDebInfo and Release images" OFF)
add_library(deluge_base_contract STATIC)
target_sources(deluge_base_contract PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    contract.cppm
)
target_sources(deluge_base_contract PRIVATE contract/backtrace.cpp)
target_include_directories(deluge_base_contract PUBLIC ${CMAKE_CURRENT_LIST_DIR}/contract/include)
target_link_libraries(deluge_base_contract PUBLIC deluge_base_site)
target_compile_features(deluge_base_contract PUBLIC cxx_std_23)
if(DELUGE_LOG_HOST_SINK)
  target_sources(deluge_base_contract PRIVATE contract/violation_host.cpp)
  # Audits always run on the host. The renderer is the host spec umbrella's or the host app's; a tree without one
  # (the ARM and UBSan spec trees) prints a violation's format text.
  target_compile_definitions(deluge_base_contract PUBLIC DELUGE_CONTRACT_HOST=1 DELUGE_CONTRACT_AUDIT=1)
  target_compile_definitions(deluge_base_contract PRIVATE
    DELUGE_CONTRACT_RENDERER=$<TARGET_EXISTS:deluge_events_c>)
  target_link_libraries(deluge_base_contract PUBLIC $<TARGET_NAME_IF_EXISTS:deluge_events_c>)
  # A host abort prints its trace symbolized through std::stacktrace, where the standard library has it (libstdc++'s
  # needs stdc++exp); elsewhere it prints the unwinder's PCs. The compiler is asked for the library, not a test
  # compile: a try_compile in a fresh tree runs before the std module manifest it loads is written (a deferred call).
  execute_process(COMMAND ${CMAKE_CXX_COMPILER} -print-file-name=libstdc++exp.a
    OUTPUT_VARIABLE _deluge_stdcxxexp OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(IS_ABSOLUTE "${_deluge_stdcxxexp}" AND EXISTS "${_deluge_stdcxxexp}")
    target_compile_definitions(deluge_base_contract PRIVATE DELUGE_CONTRACT_STACKTRACE=1)
    target_link_libraries(deluge_base_contract PRIVATE stdc++exp)
  else()
    target_compile_definitions(deluge_base_contract PRIVATE DELUGE_CONTRACT_STACKTRACE=0)
  endif()
  unset(_deluge_stdcxxexp)
else()
  target_sources(deluge_base_contract PRIVATE contract/violation_device.cpp)
  target_compile_definitions(deluge_base_contract PUBLIC DELUGE_CONTRACT_HOST=0
    DELUGE_CONTRACT_AUDIT=$<IF:$<OR:$<BOOL:${DELUGE_CONTRACT_AUDIT_DEVICE}>,$<NOT:$<CONFIG:Release,RelWithDebInfo>>>,1,0>)
endif()
target_link_libraries(deluge_base_modules PUBLIC deluge_base_contract)
deluge_library_warnings(deluge_base_contract)
