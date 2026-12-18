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

add_subdirectory(notify)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_base)
