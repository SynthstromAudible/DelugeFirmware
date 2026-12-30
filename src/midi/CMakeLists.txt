# deluge_midi — the MIDI protocol library.
#
# Pure and all but dependency-free (the standard library and the base contract): the MIDI message representation and
# the (de)serialization spec — DIN byte streams and USB-MIDI 1.0 event packets. It knows the protocol, not the hardware:
# the BSP/HAL move opaque byte buffers and do not link it. Used by the application and by the host test build (cppspec).
#
# Five modules, each at the path its name gives (scripts/check_module_layout.py), layered without cycles:
#   deluge.midi.device_id  a device's session handle (device_id.cppm)
#   deluge.midi.wire       the MIDI 1.0 message, UMP, SysEx reassembly and sending (wire.cppm, wire/)
#   deluge.midi.protocol   the protocol state a live link keeps (protocol.cppm, protocol/); imports wire
#   deluge.midi.device     endpoints, devices, settings and connections (device.cppm, device/); imports both
#   deluge.midi.seven_bit  8-bit data packed into SysEx's 7-bit bytes (seven_bit.cppm)
add_library(deluge_midi STATIC)
target_sources(deluge_midi PUBLIC FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_LIST_DIR} FILES
    device_id.cppm
    wire.cppm
    wire/message.cppm
    wire/sysex_reassembler.cppm
    wire/sysex_sender.cppm
    wire/ump.cppm
    protocol.cppm
    protocol/clock.cppm
    protocol/expression_config.cppm
    protocol/expression_input.cppm
    protocol/group_protocol.cppm
    protocol/held_notes.cppm
    protocol/member_channel_allocator.cppm
    protocol/mpe_zones.cppm
    protocol/rpn.cppm
    protocol/sysex_router.cppm
    device.cppm
    seven_bit.cppm
    device/connection.cppm
    device/device.cppm
    device/device_settings.cppm
    device/endpoint.cppm
)
# The cold code (configuring devices, endpoints and connections) is defined once here; the per-message code stays in
# the interfaces, inline.
target_sources(deluge_midi PRIVATE
    protocol/expression_config.cpp
    device/connection.cpp
    device/device.cpp
    device/endpoint.cpp
)

# Self-contained (not via SHARED_INCLUDE) so it builds in both the firmware and the standalone test project.
target_include_directories(deluge_midi PUBLIC ${CMAKE_CURRENT_LIST_DIR}/..)
target_compile_features(deluge_midi PUBLIC cxx_std_23)
target_link_libraries(deluge_midi PUBLIC deluge_base_contract deluge_base_text)

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/library_warnings.cmake)
deluge_library_warnings(deluge_midi)
