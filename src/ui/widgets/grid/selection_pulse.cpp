#include "ui/widgets/grid/selection_pulse.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

namespace deluge::ui::widgets::grid {

gfx::Color selection_pulse(gfx::Color clip, gfx::Color track, int32_t progress) {
	// Red needs a wider brightness range than the other hues; each arm divides by a constant, so no runtime division.
	const gfx::Color dimmed = track == gfx::colors::red ? clip.adjust(255, 4) : clip.adjust(255, 3);
	return gfx::Color::blend(dimmed, track.for_blur(), static_cast<uint16_t>(65536 - progress));
}

} // namespace deluge::ui::widgets::grid
