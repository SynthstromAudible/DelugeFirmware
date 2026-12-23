#pragma once

/// @file
/// @brief The host's LearnSink, built in `deluge/ports/learn_sink.cpp`.

namespace deluge::ui::scenes::bind {
class LearnSink;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's LearnSink: the learns, applied to the current song.
[[nodiscard]] deluge::ui::scenes::bind::LearnSink& learn_sink();

} // namespace deluge::ports
