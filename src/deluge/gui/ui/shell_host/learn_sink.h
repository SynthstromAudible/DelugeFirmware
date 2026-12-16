#pragma once

/// @file
/// @brief The host's LearnSink, built in `shell_host/learn_sink.cpp`.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class LearnSink;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's LearnSink: the learns, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::LearnSink& learn_sink();

} // namespace deluge::gui::shell_host
