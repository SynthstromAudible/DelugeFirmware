#pragma once

/// @file
/// @brief The host's half of the instrument clip view's steps (`deluge/ports/instrument_clip_root.cpp`).

namespace deluge::ui::scenes::bind {
class InstrumentClipRoot;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The instrument clip view's steps on the host's state.
[[nodiscard]] deluge::ui::scenes::bind::InstrumentClipRoot& instrument_clip_root();

} // namespace deluge::ports
