module deluge.ui.views.oled.clip_name;
import std.compat;
import deluge.ui.gfx.oled.font;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.misc;
import deluge.ui.widgets.oled.scroll_text;
import deluge.ui.widgets.oled.text;
import deluge.ui.gfx.oled.geometry;

namespace deluge::ui::views::oled {

void clip_name_screen(widgets::oled::OledFrame& f, const ClipNameScreen& d, widgets::core::ScrollText& name_scroll,
                      widgets::core::ScrollText& info_scroll) {
	// **`name_empty` is deliberately false even when the name IS empty**, and this is a real difference between the
	// widget and this screen. `widgets::oled::output_name`'s `name_empty` branch draws a SLOT, which is legacy's
	// substitution for an unnamed **MIDI or CV** output (main's `origin/main:src/deluge/gui/views/view.cpp`).
	// `drawOutputNameFromDetails`' name block is one `if (!isNameEmpty) ... else if (outputType == MIDI_OUT) ... else
	// if (outputType == CV)` chain, and an `OutputType::AUDIO` output with no name matches **none** of the three -- so
	// legacy draws the type text and nothing else. Passing the empty name with `name_empty = false` is what reproduces
	// that: the widget takes its draw-the-name branch and draws an empty string. Measured against legacy in
	// `tests/integration/ui/scenes/audio_clip_scene_spec.cpp`'s "unnamed output" example, which fails with `name_empty
	// = name.empty()`.
	widgets::oled::output_name(f, f.bounds(),
	                           widgets::oled::OutputNameData{
	                               .type_text = d.type_text,
	                               .name = d.name,
	                               .slot = 0,
	                               .sub_slot = -1,
	                               .name_empty = false,
	                               .edited = true,
	                           });

	// The clip's second line is drawn only inside the `!isNameEmpty` arm, and only when a clip was passed -- the audio
	// clip view passes one. `output_name`'s header leaves this line to its caller.
	if (d.name.empty()) {
		return;
	}

	// The y is legacy's `yPos = yPos + 14` over the name's own y, which `output_name` picks from the same style value.
	const bool tall = f.style.menu_base_y == widgets::core::kMenuBaseY64;
	const int32_t name_y = f.bounds().y + (tall ? widgets::core::kOutputNameY64 : widgets::core::kOutputNameY48);

	// While a clock runs `main`'s side scrollers stand at their start, their timer still running at the end pause:
	// the scroll takes up again a pause after the clocks stop.
	const auto scroll = [&](gfx::oled::Rect rect, std::string_view text, gfx::oled::FontId font,
	                        widgets::core::ScrollText& state) {
		(void)widgets::oled::scroll_text(f, rect, text, font, state, /*allow_motion=*/!d.still);
		if (d.still) {
			state.next_step_ms = f.now_ms() + widgets::core::kScrollTime;
			f.gate().request_repaint_after(widgets::core::kScrollTime, f.now_ms());
		}
	};

	// A name too wide for the panel scrolls, as legacy's side-scroller 0 does; one that fits stays as the widget
	// centred it.
	const int32_t name_h = gfx::oled::font(f.style.title_font).line_height;
	if (gfx::oled::string_width_px(d.name, f.style.title_font) > f.bounds().w) {
		scroll(gfx::oled::Rect{.x = f.bounds().x, .y = name_y, .w = f.bounds().w, .h = name_h}, d.name,
		       f.style.title_font, name_scroll);
	}

	// Centred when it fits; side-scroller 1 when it does not.
	const int32_t row_h = gfx::oled::font(f.style.row_font).line_height;
	const gfx::oled::Rect info_rect{.x = f.bounds().x, .y = name_y + 14, .w = f.bounds().w, .h = row_h};
	if (gfx::oled::scroll_width_px(d.info, f.style.row_font) > info_rect.w) {
		scroll(info_rect, d.info, f.style.row_font, info_scroll);
		return;
	}
	widgets::oled::text(f, info_rect, d.info,
	                    widgets::oled::TextStyle{.font = f.style.row_font, .align = widgets::oled::Align::Centre});
}

} // namespace deluge::ui::views::oled
