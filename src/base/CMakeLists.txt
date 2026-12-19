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

# deluge_base_modules — the base tier's C++ modules: deluge.base.contract (the leaf libraries' precondition trap) and
# deluge.base.bits (bit and shift helpers). Separate from deluge_base, which is C and reaches the BSP and HAL.
add_library(deluge_base_modules STATIC)
target_sources(deluge_base_modules PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    bits.cppm
    contract.cppm
)
target_compile_features(deluge_base_modules PUBLIC cxx_std_23)

# deluge_base_site — deluge.base.site: format text as a type ("…"_f), the format grammar, argument encoding and the
# call-site record a trace frame names. Under deluge.base.log and deluge.base.contract.
add_library(deluge_base_site STATIC)
target_sources(deluge_base_site PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    site.cppm
    site/encode.cppm
    site/record.cppm
    site/text.cppm
)
# The record is the renderer's C struct (deluge_base_events.h), whose header includes libdeluge/abi.h.
target_include_directories(deluge_base_site PUBLIC ${CMAKE_CURRENT_LIST_DIR}/events/include
    ${CMAKE_CURRENT_LIST_DIR}/../../include)
target_compile_features(deluge_base_site PUBLIC cxx_std_23)

add_subdirectory(notify)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_base)
deluge_library_warnings(deluge_base_modules)
deluge_library_warnings(deluge_base_site)
