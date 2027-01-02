#include "ui/scenes/automation/fold.h"

#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.row_colour;

namespace deluge::ui::scenes::automation {

void FoldColumn::add(const bind::FoldBar& bar) {
	if (bar.kind == bind::SquareKind::None) {
		return;
	}
	const bool tail = bar.kind == bind::SquareKind::Tail;
	if (tail && any_head_) {
		return;
	}
	if (!tail) {
		if (!any_head_) {
			// The first note starting in the column hides every tail drawn there so far.
			any_head_ = true;
			pads_ = {};
		}
		step_ = bar.highest > step_ ? bar.highest : step_;
	}
	const gfx::Color row = widgets::grid::note_row_colour(bar.hue_index);
	gfx::Color colour = row;
	if (tail) {
		colour = row.for_tail();
	}
	else if (bar.kind == bind::SquareKind::Blurred) {
		colour = row.for_blur();
	}
	for (uint8_t y = 0; y < kRows && velocity_reaches(bar.highest, y); ++y) {
		Pad& pad = pads_[y];
		if (pad.colour.count == 0 || bar.highest < pad.lowest) {
			pad.lowest = bar.highest;
			pad.colour = {};
			pad.colour.add(colour);
		}
		else if (bar.highest == pad.lowest) {
			// Another row's bar ends at the same velocity: the two overlap whole, and the pad averages them.
			pad.colour.add(colour);
		}
	}
}

std::optional<uint8_t> FoldColumn::step_velocity() const {
	return any_head_ && step_ != 0 ? std::optional{step_} : std::nullopt;
}

std::optional<gfx::Color> FoldColumn::pad(uint8_t y) const {
	const Pad& pad = pads_[y];
	return pad.colour.count != 0 ? std::optional{pad.colour.average()} : std::nullopt;
}

} // namespace deluge::ui::scenes::automation
