#include "ui/widgets/grid/selection_pulse.h"

#include "ui/gfx/grid/palette.h"

namespace deluge::ui::widgets::grid {

RGB selection_pulse(RGB clip, RGB track, int32_t progress) {
	// Red needs a wider brightness range than the other hues.
	const uint8_t divider = track == gui::colours::red ? 4 : 3;
	return RGB::blend(clip.adjust(255, divider), track.forBlur(), static_cast<uint16_t>(65536 - progress));
}

} // namespace deluge::ui::widgets::grid
