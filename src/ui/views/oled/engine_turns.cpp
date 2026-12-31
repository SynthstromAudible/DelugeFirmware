#include "ui/views/oled/engine_turns.h"

import std.compat;

import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.oled.cycles;
import deluge.ui.widgets.oled.fields;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.marks;
import deluge.ui.widgets.oled.objects;
import deluge.ui.widgets.oled.popup;

namespace deluge::ui::views::oled {

namespace {

using widgets::oled::OledFrame;

/// @brief The first row under the gold-knob strip `notification` draws.
constexpr int32_t kUnderStrip = 12;

/// @brief The gold-knob strip with @p name and @p value; then the rows under it.
gfx::oled::Rect strip(OledFrame& f, std::string_view name, std::string_view value) {
	widgets::oled::notification(f, name, value);
	const gfx::oled::Rect b = f.bounds();
	return {.x = 0, .y = kUnderStrip, .w = b.w, .h = std::max(b.h - kUnderStrip, 0)};
}

void dotted_row(OledFrame& f, int32_t y, int32_t x0, int32_t x1) {
	for (int32_t x = x0; x <= x1; x += 2) {
		f.pixel(x, y);
	}
}

void dotted_column(OledFrame& f, int32_t x, int32_t y0, int32_t y1) {
	for (int32_t y = y0; y <= y1; y += 2) {
		f.pixel(x, y);
	}
}

} // namespace

void turned_cycle(OledFrame& f, const TurnedCycle& d) {
	const gfx::oled::Rect body = strip(f, d.name, d.value);
	widgets::oled::cycle(f, body, d.reference, {.dotted = true, .cycles = 2.f});
	widgets::oled::cycle(f, body, d.live, {.cycles = 2.f});
}

void turned_table(OledFrame& f, const TurnedTable& d) {
	widgets::oled::table_ridgeline(f, strip(f, d.name, d.value), d.table, d.read);
}

void turned_object(OledFrame& f, const TurnedObject& d) {
	widgets::oled::resonator_object(f, strip(f, d.name, d.value), d.pose);
}

void turned_modes(OledFrame& f, const TurnedModes& d) {
	widgets::oled::mode_lines(f, strip(f, d.name, d.value), d.modes);
}

void turned_decay(OledFrame& f, const TurnedDecay& d) {
	const gfx::oled::Rect body = strip(f, d.name, d.value);
	const int32_t last = body.bottom() - 1;
	const int32_t top = body.y + 1;
	const float at = std::isnan(d.sixty_db) ? 1.f : std::clamp(d.sixty_db, 0.02f, 1.f);
	// The level in decibels against time: a straight fall from the top to the floor at the −60 dB point, then the floor
	std::optional<gfx::oled::Point> prev;
	for (int32_t x = body.x; x < body.right(); x++) {
		const float t = static_cast<float>(x - body.x) / static_cast<float>(std::max(body.w - 1, 1));
		const float level = std::max(1.f - (t / at), 0.f);
		const gfx::oled::Point p{.x = x,
		                         .y = last - static_cast<int32_t>(std::lround(level * static_cast<float>(last - top)))};
		if (prev) {
			f.line(prev->x, prev->y, p.x, p.y);
		}
		prev = p;
	}
	dotted_row(f, last, body.x, body.right() - 1);
	const int32_t x60 = body.x + static_cast<int32_t>(std::lround(at * static_cast<float>(body.w - 1)));
	dotted_column(f, x60, top + 5, last);
}

void turned_signed_depth(OledFrame& f, const TurnedSignedDepth& d) {
	const gfx::oled::Rect body = strip(f, d.name, d.value);
	const int32_t cx = body.x + (body.w / 2);
	const int32_t cy = body.y + (body.h / 2);
	const int32_t reach = (body.w / 2) - 4;
	const float depth = std::isnan(d.depth) ? 0.f : std::clamp(d.depth, -1.f, 1.f);
	dotted_row(f, cy, body.x, body.right() - 1);
	f.vline(cx, cy - 5, cy + 5);
	const int32_t end = cx + static_cast<int32_t>(std::lround(depth * static_cast<float>(reach)));
	for (int32_t y = cy - 2; y <= cy + 2; y++) {
		f.hline(y, cx, end);
	}
}

void turned_string(OledFrame& f, const TurnedString& d) {
	widgets::oled::string_cycle(f, strip(f, d.name, d.value), d.displacement, d.ends);
}

} // namespace deluge::ui::views::oled
