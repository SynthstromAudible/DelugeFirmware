#pragma once

#include "base/notify/outcome.h"

namespace deluge::gui::shell_host {

/// @brief Install the synchronous handler of the engines' outcomes: what was an immediate legacy call (a UI mode, a
///        legacy view's repaint, knob focus, LEDs) runs here, on the raising tier, before the queued presenters see
///        the same outcome. Called once by the composition root.
void installEngineHost();

/// @brief The handler itself, for specs that drive it directly.
void handleOutcome(const base::notify::Outcome& outcome);

} // namespace deluge::gui::shell_host
