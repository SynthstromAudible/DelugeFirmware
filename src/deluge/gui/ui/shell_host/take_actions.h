#pragma once

/// @file
/// @brief The host's TakeActions, built in `shell_host/take_actions.cpp`.

#include <cstdint>

class SampleRecorder;

namespace deluge::ui::scenes::bind {
class TakeActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's TakeActions: the recorder screen's input take, one recorder held from begin to finish or orphan.
[[nodiscard]] deluge::ui::scenes::bind::TakeActions& take_actions();

/// @brief The take `take_actions` holds.
/// @return The recorder, or null when no take is held.
[[nodiscard]] ::SampleRecorder* input_take();

} // namespace deluge::gui::shell_host
