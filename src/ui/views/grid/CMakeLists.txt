# deluge_ui_views_grid — whole pad pictures, each drawn from a plain description of what it shows. Includes only
# ui/widgets/grid, ui/widgets/core, ui/gfx/grid and the standard library (scripts/layers.toml).
add_library(deluge_ui_views_grid STATIC
  arrangement.cpp
  audio_clip.cpp
  automation.cpp
  blink.cpp
  clip_sidebar.cpp
  session_grid.cpp
  session_rows.cpp
  track_sidebar.cpp
  favourites.cpp
  keyboard.cpp
  note_grid.cpp
  note_keyboard.cpp
  marker.cpp
  pad_image.cpp
  performance.cpp
  playhead.cpp
  row_composite.cpp
  scroll_slide.cpp
  slicer.cpp
  waveform.cpp
  zoom_slide.cpp
)
target_sources(deluge_ui_views_grid PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    arrangement.cppm
    audio_clip.cppm
    automation.cppm
    blink.cppm
    clip_sidebar.cppm
    favourites.cppm
    keyboard.cppm
    marker.cppm
    note_grid.cppm
    note_keyboard.cppm
    pad_image.cppm
    performance.cppm
    playhead.cppm
    row_composite.cppm
    scroll_slide.cppm
    session_grid.cppm
    session_rows.cppm
    slicer.cppm
    track_sidebar.cppm
    waveform.cppm
    zoom_slide.cppm
)
target_compile_features(deluge_ui_views_grid PUBLIC cxx_std_23)
target_include_directories(deluge_ui_views_grid PUBLIC ${SHARED_INCLUDE})
# See src/ui/gfx/CMakeLists.txt for what DELUGE_COMMON_COMPILE_OPTIONS carries and why it is PRIVATE.
target_compile_options(deluge_ui_views_grid PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
target_link_libraries(deluge_ui_views_grid PUBLIC deluge_ui_widgets_grid)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_ui_views_grid)
