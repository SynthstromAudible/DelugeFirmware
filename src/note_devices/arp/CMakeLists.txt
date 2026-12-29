# deluge_note_devices_arp: the arpeggiator's public params (deluge.note_devices.arp.params): one table for every arp's
# owner, the values an arp plays by, and its param element's names. On the plugin types alone; scripts/check_layers.py
# (its library in scripts/layers.toml) holds it to that.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/library_warnings.cmake)

add_library(deluge_note_devices_arp STATIC)
target_sources(deluge_note_devices_arp PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR}
               FILES ${CMAKE_CURRENT_LIST_DIR}/params.cppm ${CMAKE_CURRENT_LIST_DIR}/params/table.cppm
                     ${CMAKE_CURRENT_LIST_DIR}/params/values.cppm ${CMAKE_CURRENT_LIST_DIR}/params/names.cppm)
target_compile_features(deluge_note_devices_arp PUBLIC cxx_std_23)
target_link_libraries(deluge_note_devices_arp PUBLIC deluge_plugin_types)
target_compile_options(deluge_note_devices_arp PRIVATE ${DELUGE_COMMON_COMPILE_OPTIONS})
deluge_library_warnings(deluge_note_devices_arp)
