module deluge.ui.widgets.oled.graphs;
import std.compat;
import deluge.ui.gfx.oled.font;
import deluge.ui.widgets.oled.frame;

namespace deluge::ui::widgets::oled {

namespace {

constexpr int32_t kOps = 6;

float unit(float v) {
	return std::isnan(v) ? 0.f : std::clamp(v, 0.f, 1.f);
}

int32_t scaled(float v, int32_t n) {
	return static_cast<int32_t>(std::lround(unit(v) * static_cast<float>(n)));
}

void dotted_row(OledFrame& f, int32_t y, int32_t x0, int32_t x1) {
	for (int32_t x = x0; x <= x1; x += 2) {
		f.pixel(x, y);
	}
}

void fill(OledFrame& f, gfx::oled::Rect r) {
	for (int32_t y = r.y; y < r.bottom(); y++) {
		f.hline(y, r.x, r.right() - 1);
	}
}

/// @brief The house's amount line: solid to @p v of the way from @p x0 to @p x1, dotted after.
void amount_line(OledFrame& f, int32_t y, int32_t x0, int32_t x1, float v) {
	const int32_t xv = x0 + scaled(v, x1 - x0);
	if (xv > x0) {
		f.hline(y, x0, xv);
	}
	dotted_row(f, y, xv + 2, x1);
}

} // namespace

void op_grid(OledFrame& f, gfx::oled::Rect body, const OpGrid& g) {
	constexpr int32_t kCell = 9;
	constexpr int32_t kPitchX = 11;
	constexpr int32_t kPitchY = 5;
	const int32_t rule = body.x + (kOps * kPitchX);
	const int32_t outputs = rule + 3;
	for (int32_t from = 0; from < kOps; from++) {
		const int32_t y = body.y + (from * kPitchY);
		for (int32_t to = 0; to < kOps; to++) {
			const int32_t x = body.x + (to * kPitchX);
			if (from == to) {
				f.rect({.x = x, .y = y, .w = kCell, .h = 4});
			}
			const float d = unit(g.depth[static_cast<size_t>((kOps * from) + to)]);
			if (d <= 0.f) {
				f.pixel(x + 4, y + 2);
				continue;
			}
			// Inside the cell's border, so the feedback cell's box stays whole
			const int32_t w = std::max<int32_t>(1, scaled(d, kCell - 2));
			fill(f, {.x = x + 1, .y = y + 1, .w = w, .h = 2});
		}
		if ((g.carriers & (1u << from)) != 0) {
			amount_line(f, y + 2, outputs, body.right() - 1, g.output[static_cast<size_t>(from)]);
		}
		else {
			dotted_row(f, y + 2, outputs, outputs + 4);
		}
	}
	f.vline(rule, body.y, body.bottom() - 1);
}

void op_boxes(OledFrame& f, gfx::oled::Rect body, const OpBoxes& o) {
	constexpr int32_t kW = 11;
	constexpr int32_t kH = 10;
	int32_t cols = 1;
	int32_t rows = 1;
	for (const OpBox& b : o.boxes) {
		cols = std::max<int32_t>(cols, b.col + 1);
		rows = std::max<int32_t>(rows, b.row + 1);
	}
	// Two rows clear above the first for the feedback loop; the last row's underline one row below its box
	const int32_t first = body.y + 2;
	const int32_t last = std::max(body.bottom() - kH - 2, first);
	const auto at = [&](const OpBox& b) {
		const int32_t centre = body.x + (body.w * ((2 * b.col) + 1) / (2 * cols));
		const int32_t y = rows > 1 ? first + ((last - first) * b.row / (rows - 1)) : first;
		return gfx::oled::Point{.x = centre - (kW / 2), .y = y};
	};
	for (const OpLink& l : o.links) {
		if (l.from >= o.boxes.size() || l.to >= o.boxes.size()) {
			continue;
		}
		const gfx::oled::Point a = at(o.boxes[l.from]);
		const gfx::oled::Point b = at(o.boxes[l.to]);
		if (b.y > a.y) {
			f.line(a.x + (kW / 2), a.y + kH, b.x + (kW / 2), b.y - 1);
		}
		else if (b.y < a.y) {
			f.line(a.x + (kW / 2), a.y - 1, b.x + (kW / 2), b.y + kH);
		}
		else {
			const bool right = b.x > a.x;
			f.line(right ? a.x + kW : a.x - 1, a.y + (kH / 2), right ? b.x - 1 : b.x + kW, b.y + (kH / 2));
		}
	}
	for (const OpBox& b : o.boxes) {
		const gfx::oled::Point p = at(b);
		const gfx::oled::Rect r{.x = p.x, .y = p.y, .w = kW, .h = kH};
		f.clear(r);
		f.rect(r);
		const std::array<char, 2> digit{static_cast<char>('0' + (b.number % 10)), 0};
		f.glyphs(digit.data(), p.x + 3, p.y + 1, gfx::oled::FontId::Apple7);
		// The level inverted over the number, so the number reads in either part of the box
		const int32_t h = scaled(b.level, kH - 2);
		if (h > 0) {
			f.invert({.x = p.x + 1, .y = p.y + kH - 1 - h, .w = kW - 2, .h = h});
		}
		if (b.carrier) {
			f.hline(p.y + kH + 1, p.x, p.x + kW - 1);
		}
	}
	if (o.feedback >= 0 && static_cast<size_t>(o.feedback) < o.boxes.size()) {
		const gfx::oled::Point p = at(o.boxes[static_cast<size_t>(o.feedback)]);
		f.hline(p.y + 2, p.x + kW, p.x + kW + 3);
		f.vline(p.x + kW + 3, p.y - 1, p.y + 2);
		f.hline(p.y - 1, p.x + (kW / 2), p.x + kW + 3);
	}
}

void delay_rails(OledFrame& f, gfx::oled::Rect body, const DelayRails& d) {
	constexpr int32_t kPitch = 7;
	constexpr int32_t kPulse = 6;
	const int32_t x0 = body.x + 2;
	for (size_t i = 0; i < 4; i++) {
		const int32_t y = body.y + 5 + (static_cast<int32_t>(i) * kPitch);
		const int32_t len = std::max(scaled(d.length[i], body.w - 8), kPulse);
		dotted_row(f, y, x0, x0 + len);
		f.vline(x0 + len, y - 2, y + 2);
		const int32_t h = std::max<int32_t>(1, scaled(d.energy[i], 5));
		const int32_t px = x0 + scaled(d.pulse[i], len - kPulse);
		fill(f, {.x = px, .y = y - (h / 2), .w = kPulse, .h = h});
	}
}

void chain_arrow(OledFrame& f, int32_t x, int32_t y0, int32_t y1) {
	f.vline(x, y0, y1);
	const int32_t back = y1 >= y0 ? y1 - 1 : y1 + 1;
	f.hline(back, x - 1, x + 1);
}

} // namespace deluge::ui::widgets::oled
