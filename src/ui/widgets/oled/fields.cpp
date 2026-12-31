module deluge.ui.widgets.oled.fields;
import std.compat;
import deluge.ui.widgets.oled.frame;

namespace deluge::ui::widgets::oled {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr int32_t kMaxJoin = 8; ///< Read points further apart than this many columns are not joined.

/// @brief Where a ridgeline lands in its body: columns, the back and front frames' rows, and each frame's swing.
struct Layout {
	int32_t x0;
	int32_t x1;
	int32_t back;  ///< The back frame's rest row.
	int32_t front; ///< The front frame's rest row.
	int32_t amp;   ///< Rows a ±1 value swings.
	int32_t top;   ///< The body's first row.
	int32_t last;  ///< The body's last row.

	[[nodiscard]] int32_t column(float x) const {
		return x0 + static_cast<int32_t>(std::lround(std::clamp(x, 0.f, 1.f) * static_cast<float>(x1 - x0)));
	}
	/// @brief The rest row at depth @p frame (0 back, 1 front).
	[[nodiscard]] int32_t depth(float frame) const {
		return back + static_cast<int32_t>(std::lround(std::clamp(frame, 0.f, 1.f) * static_cast<float>(front - back)));
	}
	/// @brief The row @p value draws on at depth @p frame and position @p x, tapered to the rest row at both ends.
	[[nodiscard]] int32_t row(float x, float frame, float value) const {
		const float taper = std::sin(std::clamp(x, 0.f, 1.f) * kPi);
		const int32_t y =
		    depth(frame)
		    - static_cast<int32_t>(std::lround(std::clamp(value, -1.f, 1.f) * static_cast<float>(amp) * taper));
		return std::clamp(y, top, last);
	}
};

Layout layout_for(gfx::oled::Rect body) {
	const int32_t amp = std::max(body.h / 4, 1);
	const int32_t last = body.bottom() - 1;
	return {.x0 = body.x + 4,
	        .x1 = body.right() - 5,
	        .back = std::min(body.y + amp + 1, last),
	        .front = std::max(last - (amp / 2), body.y),
	        .amp = amp,
	        .top = body.y,
	        .last = last};
}

} // namespace

void table_ridgeline(OledFrame& f, gfx::oled::Rect body, const TableFrames& t, std::span<const ReadPoint> read) {
	const Layout l = layout_for(body);
	if (l.x1 <= l.x0) {
		return;
	}
	const int32_t len = t.frame_len;
	const int32_t count = std::min<int32_t>(t.frame_count, len > 0 ? static_cast<int32_t>(t.samples.size()) / len : 0);
	const auto span = static_cast<float>(l.x1 - l.x0);
	for (int32_t k = 0; k < count; k++) {
		const float frame = count > 1 ? static_cast<float>(k) / static_cast<float>(count - 1) : 0.f;
		const std::span<const float> samples =
		    t.samples.subspan(static_cast<size_t>(k * len), static_cast<size_t>(len));
		for (int32_t x = l.x0; x <= l.x1; x++) {
			const float u = static_cast<float>(x - l.x0) / span;
			const auto i = std::min(static_cast<int32_t>(std::lround(u * static_cast<float>(len))), len - 1);
			const float v = samples[static_cast<size_t>(i)];
			const int32_t y = l.row(u, frame, std::isnan(v) ? 0.f : v);
			// Hidden-line: everything behind this frame, below its line, is gone
			f.clear({.x = x, .y = y, .w = 1, .h = std::max(l.last + 1 - y, 1)});
			if (((x - l.x0) & 1) == 0 && !std::isnan(v)) {
				f.pixel(x, y);
			}
		}
	}
	std::optional<gfx::oled::Point> prev;
	for (const ReadPoint& p : read) {
		if (std::isnan(p.x) || std::isnan(p.frame) || std::isnan(p.value)) {
			prev.reset();
			continue;
		}
		const gfx::oled::Point at{.x = l.column(p.x), .y = l.row(p.x, p.frame, p.value)};
		if (prev && std::abs(at.x - prev->x) <= kMaxJoin) {
			f.line(prev->x, prev->y, at.x, at.y);
		}
		else {
			f.pixel(at.x, at.y);
		}
		prev = at;
	}
}

} // namespace deluge::ui::widgets::oled
