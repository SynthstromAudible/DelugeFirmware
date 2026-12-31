#pragma once

/// @file
/// @brief The host's TakeActions, built in `deluge/ports/take_actions.cpp`.

class SampleRecorder;

namespace deluge::ui::scenes::bind {
class TakeActions;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's TakeActions: the recorder screen's input take, one recorder held from begin to finish or orphan.
[[nodiscard]] deluge::ui::scenes::bind::TakeActions& take_actions();

/// @brief The take `take_actions` holds.
/// @return The recorder, or null when no take is held.
[[nodiscard]] ::SampleRecorder* input_take();

} // namespace deluge::ports
