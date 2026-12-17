#include "ui/widgets/oled/misc.h"

#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/gfx/oled/icon.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/oled/detail/int_to_string.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace deluge::ui::widgets::oled {

using gfx::oled::Point;
using gfx::oled::Rect;
using gfx::oled::string_width_px;

namespace {

// Mirrors legacy's `slotToString(slot, sub_slot, buffer, 1)`: the slot in decimal, then
// `'A' + sub_slot` unless `sub_slot` is -1.
std::string_view slot_text(int32_t slot, int32_t sub_slot, std::span<char> buf) {
	std::string_view digits = detail::int_to_string(slot, 1, buf);
	if (sub_slot != -1 && digits.size() < buf.size()) {
		buf[digits.size()] = static_cast<char>(sub_slot + 'A');
		return std::string_view{buf.data(), digits.size() + 1};
	}
	return digits;
}

// One channel of vu(), as a run of lit segments across `band` with a one-row gap under it.
void vu_channel(OledFrame& f, Rect band, uint8_t level) {
	// (level + 1) * 8 / 256: 0 lights nothing, 255 lights all eight -- the eight steps
	// getMaxYDisplayForVUMeter quantises to.
	const int32_t lit = (static_cast<int32_t>(level) + 1) * 8 / 256;
	const int32_t h = std::max<int32_t>(1, band.h - 1);
	for (int32_t i = 0; i < lit; i++) {
		const int32_t x0 = band.x + i * band.w / 8;
		// `- 2`, not `- 1`: the segment's last column is *inclusive*, so stopping one short of the
		// next segment's first column still leaves them touching. This leaves one dark column
		// between segments, which is the whole point of drawing eight of them rather than a bar.
		const int32_t x1 = band.x + (i + 1) * band.w / 8 - 2;
		if (x1 >= x0) {
			f.invert(Rect{x0, band.y, x1 - x0 + 1, h});
		}
	}
}

} // namespace

void output_name(OledFrame& f, Rect rect, const OutputNameData& data) {
	// A *profile* value (`Style::menu_base_y`), not a read of the framebuffer's height: it's the
	// one panel-height-dependent number the profile carries (15 on a 64-row panel, 14 on a
	// 48-row one), so it is what this asks. Reading the canvas instead would let a mismatched
	// `(Style, Geometry)` pair take the 64-row branch with the 48-row style; now the pair cannot
	// disagree, because only the style is consulted. The four constants below stay literals --
	// ui/widgets/core/metrics.h records why they are deliberately not derived from `title_height`.
	const bool tall = f.style.menu_base_y == core::kMenuBaseY64;
	const int32_t type_y = rect.y + (tall ? core::kOutputTypeY64 : core::kOutputTypeY48);
	const int32_t name_y = rect.y + (tall ? core::kOutputNameY64 : core::kOutputNameY48);

	// Mirrors legacy's drawStringCentred(outputTypeText, yPos, kTextSpacingX, kTextSpacingY).
	// f.style.row_font is Apple7 on both profiles, i.e. that exact pair.
	const int32_t type_h = text_height_for(f.style.row_font);
	text(f, Rect{rect.x, type_y, rect.w, type_h}, data.type_text,
	     TextStyle{.font = f.style.row_font, .align = Align::Centre});

	std::array<char, 13> buf{}; // legacy's buffer[12], plus the suffix
	const std::string_view to_draw = data.name_empty ? slot_text(data.slot, data.sub_slot, std::span{buf}) : data.name;

	// Mirrors legacy's drawStringCentred / drawString at kTextTitleSpacingX, kTextTitleSizeY;
	// f.style.title_font is MetricBold9 on both profiles, i.e. that pair.
	const gfx::oled::FontId font = f.style.title_font;
	const int32_t name_h = text_height_for(font);
	// Mirrors legacy's `stringLengthPixels <= OLED_MAIN_WIDTH_PIXELS`, against the rect.
	const bool fits = string_width_px(to_draw, name_h) <= rect.w;
	text(f, Rect{rect.x, name_y, rect.w, name_h}, to_draw,
	     TextStyle{.font = font, .align = fits ? Align::Centre : Align::Left});
}

void segment_digits(OledFrame& f, Rect rect, std::span<const uint8_t, 4> segs) {
	// Legacy's rows are canvas-absolute (it drew straight onto `main` with no topmost-pixel
	// term), so they are converted the way show_decimal converts its 20 and 41.
	const auto row = [&](int32_t absolute) { return rect.y + absolute - f.origin.y; };

	for (int32_t i = 0; i < 4; i++) {
		const int32_t ix = rect.x + 33 * i + 1;
		constexpr int32_t dy = 17;
		const uint8_t seg = segs[static_cast<size_t>(i)];

		constexpr int32_t horz[] = {6, 0, 3};
		for (int32_t y = 0; y < 3; y++) {
			if ((seg & (1u << horz[y])) != 0u) {
				const int32_t ybase = row(7 + dy * y);
				f.invert(Rect{ix + 3, ybase + 0, 15, 1});
				f.invert(Rect{ix + 2, ybase + 1, 17, 1});
				f.invert(Rect{ix + 3, ybase + 2, 15, 1});
			}
		}

		constexpr int32_t vert[] = {1, 2, 5, 4};
		for (int32_t x = 0; x < 2; x++) {
			const int32_t xside = x * 2 - 1;
			for (int32_t y = 0; y < 2; y++) {
				if ((seg & (1u << vert[2 * x + y])) != 0u) {
					const int32_t xbase = ix + 18 * x + 1;
					const int32_t ybase = row(10 + dy * y);
					const int32_t yside = y * -2 + 1;
					f.invert(Rect{xbase + xside, ybase + yside, 1, 14});
					f.invert(Rect{xbase, ybase, 1, 14});
					f.invert(Rect{xbase - xside, ybase + 1, 1, 12});
				}
			}
		}

		if ((seg & (1u << 7)) != 0u) {
			f.invert(Rect{ix + 21, row(41), 3, 3}); // invertArea(ix + 21, 3, 41, 43)
		}
	}
}

void vu(OledFrame& f, Rect rect, uint8_t l, uint8_t r) {
	if (rect.w < 8 || rect.h < 2) {
		return;
	}
	const auto [top, bottom] = rect.split_rows(rect.h / 2);
	vu_channel(f, top, l);
	vu_channel(f, bottom, r);
}

void graphic(OledFrame& f, Rect rect, const uint8_t* data, int32_t w, int32_t h, int32_t bytes_tall, bool reversed) {
	f.graphic(data, rect.x, rect.y, w, h, bytes_tall, reversed);
}

void icon(OledFrame& f, Point at, const gfx::oled::Icon& i, bool reversed) {
	f.icon(i, at.x, at.y, reversed);
}

} // namespace deluge::ui::widgets::oled
