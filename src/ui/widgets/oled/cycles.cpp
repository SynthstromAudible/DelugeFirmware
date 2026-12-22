#include "ui/widgets/oled/cycles.h"

#include "ui/widgets/oled/frame.h"

import std.compat;
import deluge.ui.gfx.oled.font;

namespace deluge::ui::widgets::oled {

namespace {

/// @brief The nearest of @p samples to @p u cycles in, wrapping; NaN stays NaN.
float sample_at(std::span<const float> samples, float u) {
	const auto n = static_cast<float>(samples.size());
	const float phase = u - std::floor(u);
	const auto i = static_cast<size_t>(std::lround(phase * n)) % samples.size();
	return samples[i];
}

/// @brief The row @p v (clamped to ±1) sits on, @p amp rows each way about @p centre.
int32_t row_for(float v, int32_t centre, int32_t amp) {
	return centre - static_cast<int32_t>(std::lround(std::clamp(v, -1.f, 1.f) * static_cast<float>(amp)));
}

/// @brief A 5×5 handle centred on (@p x, @p y): hollow, or with its centre filled.
void handle_at(OledFrame& f, int32_t x, int32_t y, bool filled) {
	const gfx::oled::Rect r{.x = x - 2, .y = y - 2, .w = 5, .h = 5};
	f.clear(r);
	f.rect(r);
	if (filled) {
		f.invert({.x = x - 1, .y = y - 1, .w = 3, .h = 3});
	}
}

/// @brief Every other column of row @p y from @p x0 to @p x1.
void dotted_row(OledFrame& f, int32_t y, int32_t x0, int32_t x1) {
	for (int32_t x = x0; x <= x1; x += 2) {
		f.pixel(x, y);
	}
}

/// @brief Every other row of column @p x from @p y0 to @p y1.
void dotted_column(OledFrame& f, int32_t x, int32_t y0, int32_t y1) {
	for (int32_t y = y0; y <= y1; y += 2) {
		f.pixel(x, y);
	}
}

/// @brief @p samples across columns @p x0..x1, @p cycles times, about @p centre ±@p amp; solid joins neighbours,
///        dotted plots every other column.
void trace(OledFrame& f, int32_t x0, int32_t x1, int32_t centre, int32_t amp, std::span<const float> samples,
           float cycles, bool dotted) {
	if (samples.empty() || x1 < x0) {
		return;
	}
	const float span = x1 > x0 ? static_cast<float>(x1 - x0) : 1.f;
	std::optional<int32_t> prev;
	for (int32_t x = x0; x <= x1; x++) {
		const float v = sample_at(samples, static_cast<float>(x - x0) / span * cycles);
		if (std::isnan(v)) {
			prev.reset();
			continue;
		}
		const int32_t y = row_for(v, centre, amp);
		if (dotted) {
			if (((x - x0) & 1) == 0) {
				f.pixel(x, y);
			}
		}
		else if (prev) {
			f.line(x - 1, *prev, x, y);
		}
		else {
			f.pixel(x, y);
		}
		prev = y;
	}
}

} // namespace

void cycle(OledFrame& f, gfx::oled::Rect body, std::span<const float> samples, CycleStyle style) {
	const int32_t centre = body.y + (body.h / 2);
	if (style.centre_line) {
		dotted_row(f, centre, body.x, body.right() - 1);
	}
	trace(f, body.x, body.right() - 1, centre, std::max(body.h / 2 - 1, 0), samples, style.cycles, style.dotted);
}

void cycle_pair(OledFrame& f, gfx::oled::Rect body, const CycleRow& top, const CycleRow& bottom) {
	constexpr int32_t kLabelWidth = 10;
	const auto [upper, lower] = body.split_rows(body.h / 2);
	for (const auto& [row, area] : {std::pair{&top, upper}, std::pair{&bottom, lower}}) {
		f.glyphs(row->label, area.x, area.y + 1, gfx::oled::FontId::Apple7);
		const gfx::oled::Rect wave{.x = area.x + kLabelWidth, .y = area.y, .w = area.w - kLabelWidth, .h = area.h};
		cycle(f, wave, row->reference, {.dotted = true, .cycles = 2.f});
		cycle(f, wave, row->live, {.cycles = 2.f});
	}
}

void string_cycle(OledFrame& f, gfx::oled::Rect body, std::span<const float> displacement, StringEnds ends,
                  std::span<const float> lens) {
	constexpr int32_t kBridgeHalf = 6; // a 13-row bridge
	const int32_t x0 = body.x + 3;
	const int32_t x1 = body.right() - 4;
	const int32_t centre = body.y + (body.h / 2);
	const int32_t amp = std::max(body.h / 2 - 1, 0);
	const int32_t last = body.bottom() - 1;
	f.vline(x0 - 1, centre - kBridgeHalf, centre + kBridgeHalf);
	f.vline(x1 + 1, centre - kBridgeHalf, centre + kBridgeHalf);
	dotted_row(f, centre, x0, x1);
	if (!lens.empty()) {
		const auto span = static_cast<float>(x1 - x0);
		for (int32_t x = x0; x <= x1; x += 2) {
			const float e =
			    sample_at(lens, static_cast<float>(x - x0) / span * (1.f - (1.f / static_cast<float>(lens.size()))));
			if (!std::isnan(e)) {
				f.pixel(x, row_for(e, centre, amp));
				f.pixel(x, row_for(-e, centre, amp));
			}
		}
	}
	// The displacement runs bridge to bridge once: its last sample sits on the far bridge, not wrapped to the first.
	if (!displacement.empty()) {
		const auto n = static_cast<float>(displacement.size());
		trace(f, x0, x1, centre, amp, displacement, (n - 1.f) / n, false);
	}
	const auto along = [&](float u) { return x0 + static_cast<int32_t>(u * static_cast<float>(x1 - x0)); };
	if (ends.pickup >= 0.f) {
		dotted_column(f, along(ends.pickup), body.y, last);
	}
	if (ends.strike >= 0.f) {
		handle_at(f, along(ends.strike), last - 2, false);
	}
	if (ends.bow >= 0.f) {
		handle_at(f, along(ends.bow), last - 2, true);
	}
}

} // namespace deluge::ui::widgets::oled
