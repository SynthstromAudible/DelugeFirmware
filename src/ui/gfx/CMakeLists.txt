# deluge_ui_gfx_oled / deluge_ui_gfx_grid — pure drawing, no policy, no globals, no hardware.
# Depends on nothing but the C++ standard library, deluge_base_numeric and deluge_base_contract. Imported as the
# deluge.ui.gfx.* modules.
# Rules: src/ui/gfx/README.md; enforced by scripts/check_layers.py (the gfx libraries in scripts/layers.toml; the
# `layers` ctest).
add_library(deluge_ui_gfx_oled STATIC oled/canvas.cpp oled/font.cpp oled/icons.cpp)
target_sources(deluge_ui_gfx_oled PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    oled/metrics.cppm
    oled/geometry.cppm
    oled/projection.cppm
    oled/font.cppm
    oled/font/glyph.cppm
    oled/font/faces.cppm
    oled/canvas.cppm
    oled/icons.cppm
)
target_compile_features(deluge_ui_gfx_oled PUBLIC cxx_std_23)
target_include_directories(deluge_ui_gfx_oled PUBLIC ${SHARED_INCLUDE})
target_link_libraries(deluge_ui_gfx_oled PUBLIC deluge_base_numeric deluge_base_contract)
# The project's warning set (-Werror=switch, -Warray-bounds, -Wstack-usage, and -Wall/-Wextra
# under MAINTAINER_MODE). Defined in cmake/deluge_common_options.cmake, which the device, sim
# and tests projects all include, so these flags apply wherever this target is built. PRIVATE:
# a consumer's own warning policy is its own business.
target_compile_options(deluge_ui_gfx_oled PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
# deluge_ui_gfx_grid: deluge.ui.gfx.color, deluge.ui.gfx.palette and the grid's pad framebuffer, tweens and compositing.
add_library(deluge_ui_gfx_grid STATIC color.cpp grid/pad_grid.cpp grid/tween.cpp grid/tween/composite.cpp grid/clip_transition.cpp)
target_sources(deluge_ui_gfx_grid PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    color.cppm
    color/color.cppm
    palette.cppm
    grid/pad_grid.cppm
    grid/pad_grid/rect.cppm
    grid/tween.cppm
    grid/clip_transition.cppm
    grid/tween/composite.cppm
)
target_compile_features(deluge_ui_gfx_grid PUBLIC cxx_std_23)
target_include_directories(deluge_ui_gfx_grid PUBLIC ${SHARED_INCLUDE})
target_link_libraries(deluge_ui_gfx_grid PUBLIC deluge_base_numeric deluge_base_contract)
target_compile_options(deluge_ui_gfx_grid PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_ui_gfx_oled)
deluge_library_warnings(deluge_ui_gfx_grid)
