module deluge.ui.widgets.oled.marks;
import std.compat;
import deluge.ui.widgets.oled.frame;

namespace deluge::ui::widgets::oled {

namespace {

void dotted_column(OledFrame& f, int32_t x, int32_t y0, int32_t y1) {
	for (int32_t y = y0; y <= y1; y += 2) {
		f.pixel(x, y);
	}
}

void dotted_row(OledFrame& f, int32_t y, int32_t x0, int32_t x1) {
	for (int32_t x = x0; x <= x1; x += 2) {
		f.pixel(x, y);
	}
}

/// @brief One voice's mark at @p position (0..1) across @p body.
void voice_mark(OledFrame& f, gfx::oled::Rect body, float position, bool newest) {
	const int32_t last = body.bottom() - 1;
	const int32_t x =
	    body.x + static_cast<int32_t>(std::lround(std::clamp(position, 0.f, 1.f) * static_cast<float>(body.w - 1)));
	f.clear({.x = x - 1, .y = body.y, .w = 3, .h = body.h});
	if (newest) {
		f.vline(x, body.y, last);
	}
	else {
		dotted_column(f, x, body.y, last);
	}
}

} // namespace

void voice_marks(OledFrame& f, gfx::oled::Rect body, std::span<const float> positions) {
	if (positions.empty()) {
		return;
	}
	// The older voices first, so the newest is drawn over them
	for (size_t i = positions.size(); i-- > 1;) {
		if (!std::isnan(positions[i])) {
			voice_mark(f, body, positions[i], false);
		}
	}
	if (!std::isnan(positions[0])) {
		voice_mark(f, body, positions[0], true);
	}
}

void mode_lines(OledFrame& f, gfx::oled::Rect body, std::span<const ModeLine> modes) {
	const int32_t last = body.bottom() - 1;
	const int32_t x0 = body.x + 3;
	const int32_t span = std::max(body.w - 8, 0);
	dotted_row(f, last, body.x, body.right() - 1);
	float lo = std::numeric_limits<float>::infinity();
	float hi = 0.f;
	for (const ModeLine& m : modes) {
		if (m.ratio > 0.f && std::isfinite(m.ratio)) {
			lo = std::min(lo, m.ratio);
			hi = std::max(hi, m.ratio);
		}
	}
	const float octaves = hi > lo ? std::log2(hi / lo) : 0.f;
	for (const ModeLine& m : modes) {
		if (!(m.ratio > 0.f) || !std::isfinite(m.ratio)) {
			continue;
		}
		const float across = octaves > 0.f ? std::log2(m.ratio / lo) / octaves : 0.5f;
		const int32_t x = x0 + static_cast<int32_t>(std::lround(across * static_cast<float>(span)));
		const float level = std::isnan(m.level) ? 0.f : std::clamp(m.level, 0.f, 1.f);
		const auto h = static_cast<int32_t>(std::lround(level * static_cast<float>(body.h - 2)));
		if (h > 0) {
			f.vline(x, last - h, last);
		}
		else {
			f.pixel(x, last - 1);
		}
	}
}

void handle(OledFrame& f, int32_t x, int32_t y, bool filled) {
	const gfx::oled::Rect r{.x = x - 2, .y = y - 2, .w = 5, .h = 5};
	f.clear(r);
	f.rect(r);
	if (filled) {
		f.invert({.x = x - 1, .y = y - 1, .w = 3, .h = 3});
	}
}

} // namespace deluge::ui::widgets::oled
