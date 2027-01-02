# deluge_ui_views_oled — whole OLED screens, each drawn from a plain description of what it shows. Includes only
# ui/widgets/oled, ui/widgets/core, ui/gfx/oled and the standard library (scripts/layers.toml).
add_library(deluge_ui_views_oled STATIC
  detail/layout.cpp
  session.cpp
  session_main.cpp
  arranger.cpp
  clip_name.cpp
  clip.cpp
  keyboard.cpp
  recording.cpp
  editing.cpp
  playing.cpp
  master.cpp
  recorder.cpp
  marker.cpp
  rename.cpp
  browser.cpp
  slicer_count.cpp
  value_editor.cpp
  menu.cpp
  menu_cables.cpp
  menu_dx.cpp
  menu_midi.cpp
  menu_output_source.cpp
  menu_readout.cpp
  performance.cpp
  context_menu.cpp
  engines.cpp
  engine_turns.cpp
)
target_sources(deluge_ui_views_oled PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    arranger.cppm
    detail/layout.cppm
    browser.cppm
    clip.cppm
    clip_name.cppm
    context_menu.cppm
    editing.cppm
    engine_turns.cppm
    engines.cppm
    keyboard.cppm
    marker.cppm
    master.cppm
    menu.cppm
    menu_cables.cppm
    menu_dx.cppm
    menu_midi.cppm
    menu_output_source.cppm
    menu_readout.cppm
    performance.cppm
    playing.cppm
    recorder.cppm
    recording.cppm
    rename.cppm
    session.cppm
    session_main.cppm
    slicer_count.cppm
    value_editor.cppm
)
target_compile_features(deluge_ui_views_oled PUBLIC cxx_std_23)
target_include_directories(deluge_ui_views_oled PUBLIC ${SHARED_INCLUDE})
# See src/ui/gfx/CMakeLists.txt for what DELUGE_COMMON_COMPILE_OPTIONS carries and why it is PRIVATE.
target_compile_options(deluge_ui_views_oled PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
target_link_libraries(deluge_ui_views_oled PUBLIC deluge_ui_widgets_oled)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_ui_views_oled)
