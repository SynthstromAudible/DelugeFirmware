# deluge_storage_sample_convert_cc: the extern "C" shim (shim.cpp) the deluge_storage_sample_convert crate calls, over
# the app's sample conversion and stitching (deluge::audio::stream::convert_cluster_data, stitch_boundaries).
#
# The crate compiles no C++. A final link (the device image, the host app) takes this library from its tree's link
# closure, and the crate's own Cargo tests link it from a test tree's (its build.rs, DELUGE_CPP_TREE). Where the app
# library is built, the shim compiles as the app's own code does and the app holds the code it calls; a test tree, which
# has no app library, links the conversion kernels library its tests/support/cmake/libs.cmake defines.
add_library(deluge_storage_sample_convert_cc STATIC EXCLUDE_FROM_ALL shim.cpp)
# definitions_cxx.hpp, which convert.h includes, imports deluge.ui.gfx.oled.metrics, deluge.ui.widgets.core.metrics and
# deluge.instruments.classic.types.
target_link_libraries(deluge_storage_sample_convert_cc PRIVATE argon_module deluge_ui_gfx_oled deluge_ui_widgets_core
                      deluge_instruments_classic_public)
if(TARGET deluge_app)
  target_link_libraries(deluge_storage_sample_convert_cc PRIVATE $<COMPILE_ONLY:deluge_app>)
else()
  target_link_libraries(deluge_storage_sample_convert_cc PUBLIC deluge_storage_audio_stream_kernels)
endif()
