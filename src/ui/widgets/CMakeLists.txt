
# deluge_ui_widgets_core / deluge_ui_widgets_oled / deluge_ui_widgets_grid — the immediate-mode toolkit.
# Include only ui/**, ui/gfx/** and the standard library; oled and grid never include each other.
add_library(deluge_ui_widgets_core STATIC
  core/repaint_gate.cpp
  core/blink.cpp
  core/led_frame.cpp
  core/knob_indicator.cpp
  core/text_wrap.cpp
)
target_sources(deluge_ui_widgets_core PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    core/blink.cppm
    core/encoder_acceleration.cppm
    core/frame_context.cppm
    core/input.cppm
    core/knob_indicator.cppm
    core/led_frame.cppm
    core/metrics.cppm
    core/peaks.cppm
    core/repaint_gate.cppm
    core/response.cppm
    core/state.cppm
    core/style.cppm
    core/text_wrap.cppm
)
target_compile_features(deluge_ui_widgets_core PUBLIC cxx_std_23)
target_include_directories(deluge_ui_widgets_core PUBLIC ${SHARED_INCLUDE})
# See src/ui/gfx/CMakeLists.txt for what DELUGE_COMMON_COMPILE_OPTIONS carries and why it is PRIVATE.
target_compile_options(deluge_ui_widgets_core PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
# gfx_oled only: nothing under core/** includes anything from ui/gfx/grid (PadMask names
# kMaxGridCols in a comment, not in code), and carrying the dep here dragged gfx-grid into every
# ui-core consumer's link closure. deluge_ui_widgets_grid links it directly.
target_link_libraries(deluge_ui_widgets_core PUBLIC deluge_ui_gfx_oled)
add_library(deluge_ui_widgets_oled STATIC
  oled/frame.cpp
  oled/text.cpp
  oled/scroll_text.cpp
  oled/list.cpp
  oled/text_edit.cpp
  oled/values.cpp
  oled/value_steps.cpp
  oled/meters.cpp
  oled/threshold_meter.cpp
  oled/column_drawings.cpp
  oled/page_drawing.cpp
  oled/fx_graphs.cpp
  oled/cycles.cpp
  oled/fields.cpp
  oled/graphs.cpp
  oled/objects.cpp
  oled/marks.cpp
  oled/timeline_strips.cpp
  oled/keys.cpp
  oled/counters.cpp
  oled/scope.cpp
  oled/waveform.cpp
  oled/columns.cpp
  oled/popup.cpp
  oled/misc.cpp
  oled/routing.cpp
  oled/sample_position.cpp
  oled/rainfall.cpp
  oled/starfield.cpp
)
target_sources(deluge_ui_widgets_oled PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    oled/column_drawings.cppm
    oled/columns.cppm
    oled/counters.cppm
    oled/cycles.cppm
    oled/fields.cppm
    oled/frame.cppm
    oled/fx_graphs.cppm
    oled/graphs.cppm
    oled/keys.cppm
    oled/list.cppm
    oled/marks.cppm
    oled/meters.cppm
    oled/misc.cppm
    oled/objects.cppm
    oled/page_drawing.cppm
    oled/popup.cppm
    oled/rainfall.cppm
    oled/routing.cppm
    oled/sample_position.cppm
    oled/scope.cppm
    oled/scroll_text.cppm
    oled/starfield.cppm
    oled/text.cppm
    oled/text_edit.cppm
    oled/threshold_meter.cppm
    oled/timeline_strips.cppm
    oled/value_steps.cppm
    oled/values.cppm
    oled/waveform.cppm
)
target_compile_features(deluge_ui_widgets_oled PUBLIC cxx_std_23)
target_include_directories(deluge_ui_widgets_oled PUBLIC ${SHARED_INCLUDE})
target_compile_options(deluge_ui_widgets_oled PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
target_link_libraries(deluge_ui_widgets_oled PUBLIC deluge_ui_widgets_core deluge_ui_gfx_oled deluge_base_text)
add_library(deluge_ui_widgets_grid STATIC
  grid/columns.cpp
  grid/effects.cpp
  grid/favourites.cpp
  grid/frame.cpp
  grid/keyboard.cpp
  grid/markers.cpp
  grid/instance_row.cpp
  grid/rows.cpp
  grid/param_shortcut_overview.cpp
  grid/shortcut_blink.cpp
  grid/scroll_transition.cpp
  grid/vertical_transition.cpp
  grid/sidebar.cpp
  grid/section_pad.cpp
  grid/grid_cell.cpp
  grid/mode_column.cpp
  grid/selection_pulse.cpp
  grid/accidental_rows.cpp
  grid/row_blink.cpp
  grid/row_collapse.cpp
  grid/launch_countdown.cpp
  grid/waveform.cpp
  grid/waveform_collapse.cpp
  grid/zoom_transition.cpp
)
target_sources(deluge_ui_widgets_grid PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    grid/accidental_rows.cppm
    grid/columns.cppm
    grid/effects.cppm
    grid/favourites.cppm
    grid/frame.cppm
    grid/grid_cell.cppm
    grid/instance_row.cppm
    grid/keyboard.cppm
    grid/launch_countdown.cppm
    grid/markers.cppm
    grid/mode_column.cppm
    grid/param_shortcut_overview.cppm
    grid/row_blink.cppm
    grid/row_collapse.cppm
    grid/row_colour.cppm
    grid/rows.cppm
    grid/scroll_transition.cppm
    grid/section_pad.cppm
    grid/selection_pulse.cppm
    grid/shortcut_blink.cppm
    grid/sidebar.cppm
    grid/slides.cppm
    grid/vertical_transition.cppm
    grid/waveform.cppm
    grid/waveform_collapse.cppm
    grid/zoom_transition.cppm
)
target_compile_features(deluge_ui_widgets_grid PUBLIC cxx_std_23)
target_include_directories(deluge_ui_widgets_grid PUBLIC ${SHARED_INCLUDE})
target_compile_options(deluge_ui_widgets_grid PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
target_link_libraries(deluge_ui_widgets_grid PUBLIC deluge_ui_widgets_core deluge_ui_gfx_grid)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_ui_widgets_core)
deluge_library_warnings(deluge_ui_widgets_oled)
deluge_library_warnings(deluge_ui_widgets_grid)
