/// @file
/// @brief The halt screen drawn: its lines in the fixed-advance font, one under another.

#include "io/debug/halt_screen.h"
#include "libdeluge/tier.h"

import std;
import deluge.ui.gfx.oled.canvas;
import deluge.ui.gfx.oled.metrics;

void deluge::debug::draw_halt(std::uint32_t site, std::span<const std::uint8_t> build_id, DelugeTier context,
                              std::span<std::uint8_t, kHaltFrameBytes> frame) {
	namespace oled = deluge::ui::gfx::oled;
	oled::Canvas canvas{frame, oled::kDelugeOled};
	canvas.clear();
	std::int32_t y = oled::kDelugeOled.visible_top;
	for (const auto& line : halt_lines(site, build_id, context)) {
		canvas.draw_string_fixed_advance(line.data(), 0, y, oled::FontId::Apple7, oled::kTextSpacingX);
		y += oled::kTextSpacingY;
	}
}
