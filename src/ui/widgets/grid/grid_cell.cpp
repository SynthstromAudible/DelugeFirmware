#include "ui/widgets/grid/grid_cell.h"

#include "ui/gfx/grid/palette.h"
#include "ui/gfx/grid/rgb.h"

namespace deluge::ui::widgets::grid {

RGB grid_cell_colour(const GridCell& c) {
	namespace colours = gui::colours;
	bool greyout = c.arming_view || c.any_soloing;
	if (c.arming_view && c.armed_for_recording && c.blink_on) {
		if (c.wants_linear_record) {
			return c.overdub_clone ? colours::magenta : colours::red;
		}
		return c.overdub_clone ? colours::magenta_dull : colours::red_dull;
	}
	if (c.learn_flash) {
		if (c.learning_from_menu) {
			if (c.mute_learned) {
				return colours::midi_command;
			}
			if (c.mute_being_learned) {
				return colours::black;
			}
		}
		else {
			if (c.input_learnable && c.input_learned) {
				return colours::midi_command;
			}
			if (c.input_being_learned) {
				return colours::black;
			}
		}
	}
	RGB colour = RGB::fromHue(c.track_hue);
	if (c.arm_flash_on && c.armed) {
		return colours::black;
	}
	if (!c.arming_view && c.pulse) {
		return *c.pulse;
	}
	const bool macro_active = c.macros && c.macro_target;
	if (macro_active) {
		colour = RGB(255, 255, 255);
	}
	if (c.soloing && !c.arming_view) {
		greyout = false;
	}
	else if (!c.active) {
		const float scale = macro_active ? 64.0f : 10.0f;
		colour = colour.transform([scale](auto channel) {
			return static_cast<decltype(channel)>((static_cast<float>(channel) / 255) * scale);
		});
	}
	return greyout ? colour.greyOut(6500000) : colour;
}

} // namespace deluge::ui::widgets::grid
