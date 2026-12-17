#pragma once

/// @file
/// @brief The host's MidiFeedback, built in `shell_host/midi_feedback.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class MidiFeedback;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's MidiFeedback: MIDI follow's feedback, read and sent through the `midiFollow` engine.
[[nodiscard]] deluge::ui::scenes::bind::MidiFeedback& midi_feedback();

} // namespace deluge::gui::shell_host
