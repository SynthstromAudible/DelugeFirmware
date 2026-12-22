#pragma once

/// @file
/// @brief The host's MidiDevices, built in `shell_host/midi_devices.cpp`.

import deluge.midi.device;

namespace deluge::ui::scenes::bind {
class MidiDevices;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's MidiDevices: the cables `MIDIDeviceManager` keeps, and their own settings.
[[nodiscard]] deluge::ui::scenes::bind::MidiDevices& midi_devices();

/// @brief The device as the display names it: DIN's and each upstream port's string, or a hosted device's name.
/// @param device The cable to name.
/// @return Static or cable-owned text, so the pointer outlives the call; never null.
[[nodiscard]] char const* displayName(const deluge::midi::Device& device);

} // namespace deluge::gui::shell_host
