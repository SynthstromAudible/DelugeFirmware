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

# deluge_base_modules — the base tier's C++ modules: deluge.base.contract (the leaf libraries' precondition trap),
# deluge.base.bits (bit and shift helpers) and deluge.base.fixed_point (the fixed-point formats and their
# operations). Separate from deluge_base, which is C and reaches the BSP and HAL.
add_library(deluge_base_modules STATIC)
target_sources(deluge_base_modules PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    bits.cppm
    contract.cppm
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
    "The lowest log level compiled in: trace, debug, info, warn, error or off (empty: off in Release, debug otherwise)")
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
if(DELUGE_LOG_FLOOR)
  list(FIND _deluge_log_levels "${DELUGE_LOG_FLOOR}" _deluge_log_floor)
  if(_deluge_log_floor EQUAL -1)
    message(FATAL_ERROR "DELUGE_LOG_FLOOR=${DELUGE_LOG_FLOOR}: use one of ${_deluge_log_levels}")
  endif()
  target_compile_definitions(deluge_base_log PUBLIC DELUGE_LOG_FLOOR=${_deluge_log_floor})
else()
  target_compile_definitions(deluge_base_log PUBLIC DELUGE_LOG_FLOOR=$<IF:$<CONFIG:Release>,5,1>)
endif()
if(DELUGE_LOG_HOST_SINK)
  target_sources(deluge_base_log PRIVATE log/host_sink.cpp)
  # The renderer: the host test tree's spec umbrella, or (an empty interface) the host app's Rust link.
  target_link_libraries(deluge_base_log PUBLIC deluge_events_c)
else()
  target_sources(deluge_base_log PRIVATE log/no_sink.cpp)
endif()
deluge_library_warnings(deluge_base_log)
