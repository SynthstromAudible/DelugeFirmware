#pragma once
/// @file
/// @brief A session macro as a macros column draws it (`View::renderMacros`), from what the macros port says of it.

#include "ui/scenes/bind/ports/session_macros.h"
import deluge.ui.widgets.grid.columns;

namespace deluge::ui::scenes::services {

/// @brief Slot @p fact's cell: @p arm_flash the clip arm flash's phase, @p held whether its pad is down.
/// A clip launch whose clip the song does not hold draws as an unassigned slot, as legacy's `break` does.
[[nodiscard]] inline widgets::grid::MacroCell macro_cell(const bind::MacroFact& fact, bool arm_flash, bool held) {
	namespace grid = widgets::grid;
	grid::MacroCell cell;
	switch (fact.kind) {
	case bind::MacroKind::CLIP_LAUNCH:
		cell.kind = fact.has_clip ? grid::MacroKind::ClipLaunch : grid::MacroKind::None;
		break;
	case bind::MacroKind::OUTPUT_CYCLE:
		cell.kind = grid::MacroKind::OutputCycle;
		break;
	case bind::MacroKind::SECTION:
		cell.kind = grid::MacroKind::Section;
		break;
	case bind::MacroKind::NONE:
		cell.kind = grid::MacroKind::None;
		break;
	}
	cell.clip_active = fact.clip_active;
	cell.clip_armed = fact.clip_armed;
	cell.arm_flash = arm_flash;
	cell.held = held;
	return cell;
}

} // namespace deluge::ui::scenes::services
