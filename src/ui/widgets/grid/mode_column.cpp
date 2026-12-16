#include "ui/widgets/grid/mode_column.h"

#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/widgets/grid/frame.h"
#include <cstdint>

namespace deluge::ui::widgets::grid {

void mode_column(GridFrame& f, int32_t x, const ModeColumn& d) {
	namespace colours = gui::colours;
	for (int32_t y = 0; y < 8; ++y) {
		RGB colour = colours::black;
		bool lit = false;
		switch (y) {
		case kLaunchModeRow:
			colour = colours::green;
			lit = d.active == GridMode::Launch;
			break;
		case kEditModeRow:
			colour = colours::blue;
			lit = d.active == GridMode::Edit;
			break;
		case kLoopRow:
			if (d.loop_pads) {
				colour = colours::red;
				lit = d.loop_held;
			}
			break;
		case kLayeringRow:
			if (d.loop_pads) {
				colour = colours::magenta;
				lit = d.layering_held;
			}
			break;
		default:
			break;
		}
		(void)f.pad(x, y, colour.adjust(255, lit ? 1 : 8));
	}
}

} // namespace deluge::ui::widgets::grid
