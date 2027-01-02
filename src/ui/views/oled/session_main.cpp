module deluge.ui.views.oled.session_main;
import std.compat;
import deluge.ui.gfx.oled.font;
import deluge.base.text.number_format;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.popup;
import deluge.ui.widgets.oled.scroll_text;
import deluge.ui.widgets.oled.text;
import deluge.ui.gfx.oled.geometry;
import deluge.ui.views.oled.clip_name;

namespace deluge::ui::views::oled {

namespace {

using gfx::oled::kTextSpacingX;
using gfx::oled::kTextSpacingY;
using gfx::oled::kTextTitleSizeY;

/// The metronome, 7 columns of one byte each (main's session-screen icon).
constexpr uint8_t kMetronome[] = {0b11100000, 0b11011100, 0b11000011, 0b11100001, 0b11010011, 0b11011000, 0b11100100};
constexpr int32_t kTempoY = 3;
constexpr int32_t kNameY48 = 17;
constexpr int32_t kNameY64 = 30;
constexpr int32_t kRootY = 32;

void resting(widgets::oled::OledFrame& f, const SessionResting& d, widgets::core::ScrollText& name_scroll) {
	const int32_t w = f.bounds().w;
	const int32_t tempo_x = w - static_cast<int32_t>(d.tempo.size()) * kTextSpacingX;
	f.glyphs(d.tempo, tempo_x, kTempoY, gfx::oled::FontId::Apple7Padded);
	f.graphic(kMetronome, tempo_x - 10, kTempoY, 7, 8, 1);

	const std::string_view name = d.song_name.empty() ? std::string_view{"UNSAVED"} : d.song_name;
	const bool tall = f.style.menu_base_y == widgets::core::kMenuBaseY64;
	const int32_t name_y = tall ? kNameY64 : kNameY48;
	if (gfx::oled::string_width_px(name, gfx::oled::FontId::MetricBold9) <= w) {
		widgets::oled::text(
		    f, gfx::oled::Rect{0, name_y, w, kTextTitleSizeY}, name,
		    widgets::oled::TextStyle{.font = f.style.title_font, .align = widgets::oled::Align::Centre});
	}
	else {
		(void)widgets::oled::scroll_text(f, gfx::oled::Rect{0, name_y, w, kTextTitleSizeY}, name, f.style.title_font,
		                                 name_scroll);
	}
	f.glyphs(d.root_and_scale, 0, kRootY, gfx::oled::FontId::Apple7Padded);
}

} // namespace

void session_main(widgets::oled::OledFrame& f, const SessionMain& d, widgets::core::ScrollText& name_scroll,
                  widgets::core::ScrollText& info_scroll) {
	if (const auto* rest = std::get_if<SessionResting>(&d)) {
		resting(f, *rest, name_scroll);
	}
	else if (const auto* held = std::get_if<ClipNameScreen>(&d)) {
		clip_name_screen(f, *held, name_scroll, info_scroll);
	}
	else if (const auto* notice = std::get_if<SessionNotice>(&d)) {
		widgets::oled::popup_text(f, notice->text, widgets::oled::PopupStyle::Permanent);
	}
}

std::string launch_countdown_text(int32_t remaining) {
	return remaining > 16 ? "Bars Remaining: " + base::text::int_text(((remaining - 1) >> 4) + 1)
	                      : "Beats Remaining: " + base::text::int_text(((remaining - 1) >> 2) + 1);
}

std::string loops_remaining_text(int32_t repeats) {
	return "Loops remaining: " + base::text::int_text(repeats);
}

} // namespace deluge::ui::views::oled
