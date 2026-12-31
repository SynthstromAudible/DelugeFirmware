#pragma once

/// @file
/// @brief The host's EngineViewPort, built in `ports/engine_view.cpp`.

namespace deluge::ui::scenes::bind {
class EngineViewPort;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The host's EngineViewPort: the watch list down to the render, the newest record up, each drawing from the
///        watched engine's own drawing library.
[[nodiscard]] deluge::ui::scenes::bind::EngineViewPort& engine_view();

} // namespace deluge::ports
