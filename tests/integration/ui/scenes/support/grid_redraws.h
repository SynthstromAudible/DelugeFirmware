#pragma once

/// @file
/// @brief The pad redraws asked of the shell, as a spec reads them.

#include "base/notify/dirty_set.h"

namespace deluge::ui::scenes::spec {

/// @brief Which parts of the pads the shell was asked to draw again.
struct GridRedraws {
	bool main_pads = false; ///< the main pads (`Dirty::GridMain`)
	bool sidebar = false;   ///< the sidebar (`Dirty::GridSidebar`)
};

/// @brief The pad redraws asked for since they were last taken, taken: a spec calls this before the step it checks, to
///        start from none, and after it, to read what it asked.
///
/// A redraw raises its fact for every consumer. This takes the legacy consumer's copy, which nothing reads for the
/// pads, so the shell's stays and the shell still draws what was asked.
[[nodiscard]] inline GridRedraws take_grid_redraws() {
	using deluge::base::notify::Dirty;
	using deluge::base::notify::DirtyConsumer;
	deluge::base::notify::DirtySet& pending = deluge::base::notify::dirty();
	return {.main_pads = pending.take_one(DirtyConsumer::Legacy, Dirty::GridMain),
	        .sidebar = pending.take_one(DirtyConsumer::Legacy, Dirty::GridSidebar)};
}

} // namespace deluge::ui::scenes::spec
