module deluge.ui.widgets.grid.grid_cell;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

namespace deluge::ui::widgets::grid {

namespace {

namespace colors = deluge::ui::gfx::colors;

/// @brief The arming blink's colour, when the cell is armed to record and the blink is on.
std::optional<gfx::Color> recording_blink(const GridCell& c) {
	if (!c.arming_view || !c.armed_for_recording || !c.blink_on) {
		return std::nullopt;
	}
	if (c.wants_linear_record) {
		return c.overdub_clone ? colors::magenta : colors::red;
	}
	return c.overdub_clone ? colors::magenta_dull : colors::red_dull;
}

/// @brief The MIDI learn flash's colour, when a learn flash is showing something on this cell.
std::optional<gfx::Color> learn_flash(const GridCell& c) {
	if (!c.learn_flash) {
		return std::nullopt;
	}
	const bool learned = c.learning_from_menu ? c.mute_learned : (c.input_learnable && c.input_learned);
	const bool being_learned = c.learning_from_menu ? c.mute_being_learned : c.input_being_learned;
	if (learned) {
		return colors::midi_command;
	}
	if (being_learned) {
		return colors::black;
	}
	return std::nullopt;
}

} // namespace

gfx::Color grid_cell_colour(const GridCell& c) {
	if (const auto blink = recording_blink(c)) {
		return *blink;
	}
	if (const auto flash = learn_flash(c)) {
		return *flash;
	}
	if (c.arm_flash_on && c.armed) {
		return colors::black;
	}
	if (!c.arming_view && c.pulse) {
		return *c.pulse;
	}
	const bool macro_active = c.macros && c.macro_target;
	gfx::Color colour = macro_active ? gfx::Color::monochrome(255) : gfx::Color::from_hue(c.track_hue);
	bool greyout = c.arming_view || c.any_soloing;
	if (c.soloing && !c.arming_view) {
		greyout = false;
	}
	else if (!c.active) {
		const float scale = macro_active ? 64.0F : 10.0F;
		colour = colour.transform([scale](auto channel) {
			return static_cast<decltype(channel)>((static_cast<float>(channel) / 255) * scale);
		});
	}
	return greyout ? colour.grey_out(6500000) : colour;
}

} // namespace deluge::ui::widgets::grid
