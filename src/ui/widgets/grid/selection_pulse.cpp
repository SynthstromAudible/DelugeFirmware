#include "ui/widgets/grid/selection_pulse.h"

#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"
import std.compat;

namespace deluge::ui::widgets::grid {

RGB selection_pulse(RGB clip, RGB track, int32_t progress) {
	// Red needs a wider brightness range than the other hues; each arm divides by a constant, so no runtime division.
	const RGB dimmed = track == gui::colours::red ? clip.adjust(255, 4) : clip.adjust(255, 3);
	return RGB::blend(dimmed, track.forBlur(), static_cast<uint16_t>(65536 - progress));
}

} // namespace deluge::ui::widgets::grid
