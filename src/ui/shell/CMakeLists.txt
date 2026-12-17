# deluge_ui_shell — surfaces, scene stack, input lowering, services, tick, flush.
# May include ui/shell/**, ui/**, ui/gfx/**, base/**, libdeluge/**, midi/** (the MIDI protocol library, for
# `midi::DeviceId`) and the standard library only.
add_library(deluge_ui_shell STATIC profile.cpp surfaces.cpp board_surfaces.cpp scene_stack.cpp input_lowering.cpp router.cpp notices.cpp leds.cpp shell.cpp screensaver.cpp loading_scene.cpp profiles/deluge.cpp profiles/test_board.cpp)
target_include_directories(deluge_ui_shell PUBLIC ${SHARED_INCLUDE})
# <libdeluge/...> boundary headers. Spelled relative to this file (not ${CMAKE_SOURCE_DIR}/include,
# which only resolves to the repo's include/ when this is built from the top-level project --
# the tests/ and src/platform/host/ projects each have their own, different CMAKE_SOURCE_DIR). Mirrors
# tests/spec_alloc/CMakeLists.txt and its siblings, which need the same headers from inside the
# tests project.
target_include_directories(deluge_ui_shell PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../../../include)
target_link_libraries(deluge_ui_shell PUBLIC deluge_ui_widgets_core deluge_ui_widgets_oled deluge_ui_widgets_grid deluge_base_notify deluge_midi)
target_compile_options(deluge_ui_shell PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
set_target_properties(deluge_ui_shell PROPERTIES CXX_STANDARD 26 CXX_STANDARD_REQUIRED YES)
# UI code, run at menu and input rate: built for size, as deluge_ui_scenes_bind is.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/optimise_for_size.cmake)
deluge_optimise_target_for_size(deluge_ui_shell)

include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_ui_shell)
