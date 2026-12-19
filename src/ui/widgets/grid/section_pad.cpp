#include "ui/widgets/grid/section_pad.h"

#include "ui/widgets/grid/frame.h"
import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

namespace deluge::ui::widgets::grid {

gfx::Color section_colour(const SectionPad& p) {
	if (p.learn_flash && p.learned) {
		return gfx::colors::midi_command;
	}
	if (p.learn_flash && p.learning) {
		return p.colour.dim();
	}
	return p.colour;
}

void section_pad(GridFrame& f, int32_t x, int32_t y, const SectionPad& p) {
	(void)f.pad(x, y, section_colour(p));
}

} // namespace deluge::ui::widgets::grid
