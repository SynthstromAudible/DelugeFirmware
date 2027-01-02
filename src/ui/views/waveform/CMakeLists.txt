# deluge_ui_views_waveform: a waveform view's columns, peaks and navigation, with no sample behind them. Modules over the
# standard library and base's numeric division; scripts/check_layers.py enforces that (scripts/layers.toml, library
# `ui-views-waveform`).
add_library(deluge_ui_views_waveform STATIC)
target_sources(deluge_ui_views_waveform PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    peaks.cppm
    view.cppm
)
target_compile_features(deluge_ui_views_waveform PUBLIC cxx_std_23)
# Modules are named "deluge.ui.views.waveform.*"; the include root stays src/, three levels up, for what they include.
target_include_directories(deluge_ui_views_waveform PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../../..)
# See src/ui/gfx/CMakeLists.txt for what DELUGE_COMMON_COMPILE_OPTIONS carries and why it is PRIVATE.
target_compile_options(deluge_ui_views_waveform PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
target_link_libraries(deluge_ui_views_waveform PUBLIC deluge_base_numeric)
