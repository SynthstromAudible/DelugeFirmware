#pragma once

/// @file
/// @brief Nothing staged for a spec example (`deluge::ports::view::stage`), and what was staged put back however the
///        example ends.

#include "support/held_gestures.h"

namespace deluge::ui::scenes::spec {

/// @brief No gesture staged for the guard's lifetime, then what was staged restored.
struct UiModeGuard : HeldGestures {
	UiModeGuard() : HeldGestures({}) {}
};

} // namespace deluge::ui::scenes::spec
