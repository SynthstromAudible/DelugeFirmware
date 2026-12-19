#include "ui/widgets/oled/text.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/oled/frame.h"

import std.compat;

import deluge.ui.gfx.oled.canvas;
import deluge.ui.gfx.oled.font;

namespace deluge::ui::widgets::oled {

using gfx::oled::FontId;
using gfx::oled::Rect;
using gfx::oled::Size;
using gfx::oled::string_width_px;

void row_text(OledFrame& f, int32_t first_y, int32_t row, int32_t pitch, std::string_view s, TextStyle ts) {
	text(f,
	     Rect{.x = f.bounds().x,
	          .y = first_y + row * pitch,
	          .w = f.bounds().w,
	          .h = gfx::oled::font(ts.font).line_height},
	     s, ts);
}

Size measure(std::string_view s, FontId font) {
	return Size{.w = string_width_px(s, font), .h = gfx::oled::font(font).line_height};
}

namespace {

/// Port of `Canvas::drawStringCentredShrinkIfNecessary`, with the rect's width standing in
/// for the panel width the legacy routine hard-coded.
///
/// The unsigned arithmetic is the legacy arithmetic, with `s.length()` narrowed to uint32_t
/// so the host (64-bit size_t) and the device (32-bit) agree bit for bit.
void centred_shrink(OledFrame& f, Rect rect, std::string_view s, FontId font) {
	const uint32_t length = static_cast<uint32_t>(s.length());
	if (length == 0 || rect.w <= 0) {
		return; // the legacy routine divided by length without checking
	}

	const int32_t text_width = gfx::oled::font(font).nominal_advance;
	const int32_t text_height = gfx::oled::font(font).line_height;
	const int32_t max_text_width = static_cast<uint32_t>(rect.w) / length;
	if (text_width <= max_text_width) {
		const int32_t pixel_x =
		    rect.x + static_cast<int32_t>((static_cast<uint32_t>(rect.w) - text_width * length) >> 1);
		f.glyphs(s, pixel_x, rect.y, font, 0, rect.right());
		return;
	}

	// Step down the ladder of fonts to the largest whose line is no taller than this one's scaled by the advance that
	// fits, then re-centre vertically in the space the original line would have taken.
	const auto scaled_height =
	    static_cast<int32_t>(static_cast<uint32_t>(text_height * max_text_width) / static_cast<uint32_t>(text_width));
	FontId smaller = FontId::Px5;
	if (scaled_height >= 20) {
		smaller = FontId::MetricBold20;
	}
	else if (scaled_height >= 13) {
		smaller = FontId::MetricBold13;
	}
	else if (scaled_height >= 10) {
		smaller = FontId::MetricBold9;
	}
	else if (scaled_height >= 7) {
		smaller = FontId::Apple7;
	}
	rect.y += (text_height - gfx::oled::font(smaller).line_height) >> 1;
	const int32_t pixel_x =
	    rect.x + static_cast<int32_t>((static_cast<uint32_t>(rect.w) - max_text_width * length) >> 1);
	f.glyphs_fixed_advance(s, pixel_x, rect.y, smaller, max_text_width, 0, rect.right());
}

/// Port of `Canvas::draw_string_fitted(string, box_x, pixel_y, font, box_width)`, with the rect
/// standing in for the `pixel_x` / `total_width` pair.
///
/// A legacy quirk is kept rather than fixed: it rounds the left padding *up* ("1px right is better than 1px left"),
/// which differs from drawStringCentred's `>> 1` when `total_width` is odd. A `std::string_view` subrange replaces the
/// legacy 24-char stack buffer; trimming is the same loop.
void centred_truncate(OledFrame& f, Rect rect, std::string_view s, FontId font) {
	constexpr size_t kMaxChars = 24;
	size_t length = std::min(s.length(), kMaxChars);

	int32_t string_width = 0;
	while ((string_width = string_width_px(s.substr(0, length), font)) >= rect.w - 3) {
		if (length == 0) {
			break; // nothing left to trim (the legacy resize() would have underflowed here)
		}
		length--;
	}

	const float padding = static_cast<float>(rect.w - string_width) / 2.0f;
	int32_t padding_as_int = static_cast<int32_t>(padding);
	if (padding != static_cast<float>(padding_as_int)) {
		padding_as_int++;
	}

	f.glyphs(s.substr(0, length), rect.x + padding_as_int, rect.y, font, 0, rect.right());
}

} // namespace

void text(OledFrame& f, Rect rect, std::string_view s, TextStyle ts) {
	if (ts.shrink) {
		centred_shrink(f, rect, s, ts.font);
		return;
	}
	if (ts.truncate) {
		centred_truncate(f, rect, s, ts.font);
		return;
	}

	int32_t x = rect.x;
	switch (ts.align) {
	case Align::Left:
		break;
	case Align::Centre:
		// drawStringCentred: `centrePos - (stringWidth >> 1)`, about the rect's centre. NOT
		// `(rect.w - width) / 2` -- for an odd string width those differ by a pixel, and the
		// legacy routines both land the extra pixel on the left (i.e. text 1px right).
		x = rect.x + rect.w / 2 - (measure(s, ts.font).w >> 1);
		break;
	case Align::Right:
		// drawStringAlignRight: `rightPos - stringWidth`, rightPos exclusive.
		x = rect.right() - measure(s, ts.font).w;
		break;
	}
	f.glyphs(s, x, rect.y, ts.font, 0, rect.right());
}

void title(OledFrame& f, std::string_view s, bool underline) {
	// The face is the style's, not a fixed font. Both shipped profiles set MetricBold9, the font
	// Canvas::draw_screen_title draws in, so the pixels are unchanged; a profile that picks a
	// bigger title face now actually gets it.
	f.glyphs(s, 0, core::kTitleY, f.style.title_font);
	if (underline) {
		// The rule sits on the band's last row: `Style::title_height`, which is `kTitleSeparatorY`
		// on both shipped profiles (pinned by the static_asserts in ui/widgets/core/style.h), so a profile
		// with a taller title face moves its separator down with it.
		f.hline(f.style.title_height, 0, f.bounds().w - 1);
	}
}

void title_note(OledFrame& f, std::string_view s, std::string_view note) {
	if (note.empty()) {
		title(f, s);
		return;
	}
	const int32_t w = f.bounds().w;
	const auto note_x = static_cast<int32_t>(w - static_cast<int32_t>(note.size()) * core::kTextSpacingX);
	f.region({0, 0, std::max(0, note_x - 4), f.style.title_height}, false,
	         [&](OledFrame& band) { title(band, s, false); });
	f.hline(f.style.title_height, 0, w - 1);
	f.glyphs(note, note_x, 1, FontId::Apple7Padded);
}

void title_badge(OledFrame& f, const gfx::oled::Icon& i) {
	// `OLED_MAIN_WIDTH_PIXELS - 10` against the frame's own width; `+ 1` and the row below the icon's own eight are
	// legacy's (the `lockIcon` draw and its `invertArea` in main's `SampleMarkerEditor::renderOLED`,
	// `origin/main:src/deluge/gui/ui/sample_marker_editor.cpp`).
	const int32_t x = f.bounds().w - 10;
	const int32_t y = core::kTitleBadgeY;
	f.icon(i, x, y);
	// The ninth row: a one-pixel-high invert of the blank row under the icon. `Rect` is
	// {x, y, w, h}, so this is legacy's `invertArea(x, width, startY, endY)` with startY == endY.
	f.invert(gfx::oled::Rect{x, y + i.height, i.width, 1});
}

} // namespace deluge::ui::widgets::oled
