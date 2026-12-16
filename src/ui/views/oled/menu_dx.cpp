/// @file
/// @brief The menu's DX7 parameter page. See `views/oled/menu_dx.h`.

#include "ui/views/oled/menu_dx.h"

#include "ui/gfx/oled/font.h"
#include "ui/gfx/oled/geometry.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/detail/int_to_string.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text.h"
#include "ui/widgets/oled/values.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace deluge::ui::views::oled {

namespace {

using gfx::oled::kTextHugeSizeY;
using gfx::oled::kTextHugeSpacingX;
using gfx::oled::kTextSizeYUpdated;
using gfx::oled::kTextSpacingX;
using gfx::oled::kTextTitleSizeY;
using gfx::oled::kTextTitleSpacingX;
using gfx::oled::Rect;
using widgets::oled::OledFrame;
using widgets::oled::detail::int_to_string;

/// @brief `origin/main:src/deluge/gui/menu_item/dx/param.cpp`'s `show`: @p text on one of the page's two rows at a
///        character column, inverted when it is the param shown.
void show(OledFrame& p, std::string_view text, int32_t row, int32_t column, bool inverted = false) {
	const int32_t y = 7 + (2 + row) * (kTextSizeYUpdated + 2);
	const int32_t x = 5 + column * kTextSpacingX;
	p.glyphs(text, x, y, kTextSpacingX, kTextSizeYUpdated);
	if (inverted) {
		p.invert(Rect{x - 1, y - 1, kTextSpacingX * static_cast<int32_t>(text.size()) + 1, kTextSizeYUpdated + 2});
	}
}

/// @brief `show`'s number form: at least two digits (`intToString(value, digits, 2)`).
void show(OledFrame& p, int32_t value, int32_t row, int32_t column, bool inverted = false) {
	std::array<char, 12> digits{};
	show(p, int_to_string(value, 2, digits), row, column, inverted);
}

/// @brief `renderEnvelope`: rates over levels.
void draw_envelope(OledFrame& p, const MenuDxParam& m) {
	show(p, "rate", 0, 0);
	show(p, "levl", 1, 0);
	for (int32_t i = 0; i < 4; i++) {
		show(p, m.op[i], 0, 5 + i * 3, i == m.selected);
		show(p, m.op[4 + i], 1, 5 + i * 3, i + 4 == m.selected);
	}
}

/// @brief `renderScaling`: the two depths over the two curves, the breakpoint between them.
void draw_scaling(OledFrame& p, const MenuDxParam& m) {
	for (int32_t i = 0; i < 2; i++) {
		show(p, m.op[9 + i], 0, 1 + i * 11, 9 + i == m.selected);
		show(p, m.curves[i], 1, 1 + i * 11, 11 + i == m.selected);
	}
	const int32_t y = 7 + 2 * (kTextSizeYUpdated + 2) + ((kTextSizeYUpdated + 1) >> 1);
	const int32_t x = 14 + 6 * kTextSpacingX;
	std::array<char, 12> digits{};
	p.glyphs(int_to_string(m.op[8], 2, digits), x, y, kTextSpacingX, kTextSizeYUpdated);
	if (m.selected == 8) {
		p.invert(Rect{x - 1, y - 1, kTextSpacingX * 2 + 1, kTextSizeYUpdated + 2});
	}
}

/// @brief `renderSensParams`.
void draw_sensitivity(OledFrame& p, const MenuDxParam& m) {
	show(p, "rate scale", 0, 1);
	show(p, m.op[13], 0, 12, m.selected == 13);
	show(p, "ampmod", 1, 0);
	show(p, m.op[14], 1, 7, m.selected == 14);
	show(p, "velo", 1, 11);
	show(p, m.op[15], 1, 16, m.selected == 15);
}

/// @brief `renderTuning`: the mode, coarse, fine and detune (shown from -7), then the level.
void draw_tuning(OledFrame& p, const MenuDxParam& m) {
	show(p, m.op[17] != 0 ? "fixed" : "ratio", 0, 1, m.selected == 17);
	for (int32_t i = 0; i < 3; i++) {
		int32_t value = m.op[18 + i];
		if (i + 18 == 20) {
			value -= 7;
		}
		show(p, value, 0, 7 + i * 3, i + 18 == m.selected);
	}
	show(p, "level", 1, 1);
	show(p, m.op[16], 1, 7, m.selected == 16);
}

/// @brief `renderLFO`, its bytes 137 to 143 as `m.lfo[0]` to `m.lfo[6]`.
void draw_lfo(OledFrame& p, const MenuDxParam& m) {
	for (int32_t i = 0; i < 2; i++) {
		show(p, m.lfo[i], 0, 1 + i * 3, i == m.selected);
	}
	for (int32_t i = 0; i < 2; i++) {
		show(p, i == 0 ? "pitch" : "  amp", 1, 1 + i * 9);
		show(p, m.lfo[2 + i], 1, 1 + i * 9 + 6, i + 2 == m.selected);
	}
	show(p, m.lfo[4] != 0 ? "sync" : "    ", 0, 7, m.selected == 4);
	show(p, m.lfo_shape, 0, 12, m.selected == 5);
	std::array<char, 12> digits{};
	show(p, int_to_string(m.lfo[6], 1, digits), 1, 10, m.selected == 6);
}

/// @brief `renderAlgorithm`: a "#NN" badge inverted at the title's right, and the diagram.
void draw_algorithm(OledFrame& p, int32_t top, const MenuDxParam& m) {
	std::array<char, 12> badge{'#'};
	const std::string_view digits = int_to_string(m.algorithm + 1, 2, std::span{badge}.subspan(1));
	badge[1 + digits.size()] = '\0';
	constexpr int32_t kBadgePadding = 2;
	const int32_t width = p.canvas.get_string_width_in_pixels(badge.data(), kTextTitleSizeY);
	const int32_t panel_width = p.bounds().w;
	const int32_t separator_y = 12 + top; // `kScreenTitleSeparatorY`
	const int32_t x = panel_width - width - 2 * kBadgePadding;
	p.glyphs(std::string_view{badge.data(), 1 + digits.size()}, x + kBadgePadding, top + 1, kTextTitleSpacingX,
	         kTextTitleSizeY);
	p.invert(Rect{x, top, panel_width - x, separator_y - 2 - top + 1});
	if (!m.diagram.data.empty()) {
		p.graphic(m.diagram.data.data(), m.diagram.x, m.diagram.y, m.diagram.width, m.diagram.height,
		          m.diagram.num_bytes_tall);
	}
}

} // namespace

widgets::core::Response menu_dx_param(OledFrame& f, const MenuDxParam& m) {
	widgets::oled::title(f, m.title);
	const widgets::core::Response resp = widgets::oled::select_press(f); // SELECT goes up
	// Legacy draws in the canvas's own coordinates, the rows above the panel's visible top included.
	OledFrame p = widgets::oled::panel_frame(f);
	switch (m.layout) {
	case MenuDxParam::Layout::None:
		break;
	case MenuDxParam::Layout::Number: {
		std::array<char, 12> digits{};
		p.glyphs(int_to_string(m.number, m.number_digits, digits), 50, 20, kTextHugeSpacingX, kTextHugeSizeY);
		break;
	}
	case MenuDxParam::Layout::Envelope:
		draw_envelope(p, m);
		break;
	case MenuDxParam::Layout::Scaling:
		draw_scaling(p, m);
		break;
	case MenuDxParam::Layout::Sensitivity:
		draw_sensitivity(p, m);
		break;
	case MenuDxParam::Layout::Tuning:
		draw_tuning(p, m);
		break;
	case MenuDxParam::Layout::Lfo:
		draw_lfo(p, m);
		break;
	case MenuDxParam::Layout::Algorithm:
		draw_algorithm(p, f.origin.y, m);
		break;
	}
	return resp;
}

} // namespace deluge::ui::views::oled
