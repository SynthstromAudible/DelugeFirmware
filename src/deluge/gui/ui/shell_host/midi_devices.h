#pragma once

/// @file
/// @brief The host's MidiDevices, built in `shell_host/midi_devices.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class MidiDevices;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's MidiDevices: the cables `MIDIDeviceManager` keeps, and their own settings.
[[nodiscard]] deluge::ui::scenes::bind::MidiDevices& midi_devices();

} // namespace deluge::gui::shell_host
