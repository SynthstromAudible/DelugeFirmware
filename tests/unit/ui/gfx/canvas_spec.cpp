
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>

#include "support/spec_main.h"

#include "cppspec.hpp"

import deluge.ui.gfx.oled.canvas;

namespace g = deluge::ui::gfx::oled;

namespace {
// 8x8 arrow, as used by the icon golden scene: one byte per column, bit 0 = top.
constexpr uint8_t kArrowData[8] = {0x18, 0x18, 0x18, 0x7E, 0x3C, 0x18, 0x00, 0x00};
constexpr g::Icon kArrow{kArrowData, 8, 8, 1};
} // namespace

// clang-format off
describe canvas("gfx::oled::Canvas", $ {
	it("draws into caller storage of the right size", _ {
		uint8_t store[768] = {};
		g::Canvas c(store, g::kDelugeOled);
		c.draw_pixel(3, 9);
		expect(store[1 * 128 + 3]).to_equal(uint8_t(1 << 1));
		expect(c.bytes().size()).to_equal(size_t(768));
	});

	it("accepts storage sized exactly to the geometry", _ {
		// The constructor's precondition is `storage.size() >= g.bytes()`; kDelugeOled needs
		// (48/8) * 128 == 768. Exactly 768 is the boundary case and must be accepted, so the
		// assert cannot have been written as a strict `>`.
		// The undersized case is deliberately NOT exercised: it trips an assert(), and CppSpec
		// has no death-test facility to catch the resulting abort.
		expect(g::kDelugeOled.bytes()).to_equal(uint32_t(768));
		uint8_t exact[768] = {};
		g::Canvas c(std::span<uint8_t>(exact, 768), g::kDelugeOled);
		expect(c.bytes().size()).to_equal(size_t(768));
		c.draw_pixel(127, 47); // the last pixel of the last page still lands inside the span
		expect(exact[5 * 128 + 127]).to_equal(uint8_t(1 << 7));
	});

	it("respects a 128x64 geometry and never writes past the caller's span", _ {
		// The canvas gets the middle 1024 bytes; the 32 bytes on either side are guard
		// bytes that nothing on-canvas may touch.
		uint8_t store[32 + 1024 + 32] = {};
		g::Canvas c(std::span<uint8_t>(&store[32], 1024), g::Geometry{128, 64, 0});
		c.clear();
		c.draw_horizontal_line(63, 0, 127);        // last row exists on 64-tall
		expect(c.bytes()[7 * 128 + 5]).to_equal(uint8_t(0x80));
		c.draw_string("EDGE", 100, 50, deluge::ui::gfx::oled::FontId::Apple7);      // clipped, no write past the buffer
		c.draw_string("Y", 0, 64, deluge::ui::gfx::oled::FontId::Apple7);           // first row past the bottom page
		c.draw_string("Y", 0, -8, deluge::ui::gfx::oled::FontId::Apple7);           // one page above the top
		c.draw_icon(kArrow, -4, 0);                // off the left edge
		c.draw_icon(kArrow, 126, 24);              // straddling the right edge
		c.draw_graphic_multi_line(kArrowData, 128, 8, 8, 8, 1); // exactly off the right edge
		expect(c.bytes().size()).to_equal(size_t(1024));
		bool guardsIntact = true;
		for (int i = 0; i < 32; i++) guardsIntact &= (store[i] == 0) && (store[32 + 1024 + i] == 0);
		expect(guardsIntact).to_be_true();
	});

	it("resolves kEdge and kCentre against the geometry", _ {
		g::OwnedCanvas<g::Geometry{64, 16, 0}> narrow;
		narrow.clear();
		narrow.draw_string_align_right("R", 4, deluge::ui::gfx::oled::FontId::Apple7); // right_pos defaults to kEdge == 64
		bool anyInLastCols = false;
		for (int x = 56; x < 64; x++) anyInLastCols |= (narrow.bytes()[x] | narrow.bytes()[64 + x]) != 0;
		expect(anyInLastCols).to_be_true();
	});

	it("clears only the rows between an area's edges when both edges fall in one 8-row band", _ {
		uint8_t store[768];
		g::Canvas c(store, g::kDelugeOled);
		std::memset(store, 0xFF, sizeof store);
		c.clear_area_exact(10, 10, 14, 14); // rows 10..14, inside the band 8..15
		for (int x = 9; x <= 15; x++) {
			const bool inside = x >= 10 && x <= 14;
			// Bits 2..6 of the band byte are rows 10..14: cleared inside the columns, the rest kept.
			expect(static_cast<int>(store[1 * 128 + x])).to_equal(inside ? 0x83 : 0xFF);
		}
		c.clear_area_exact(20, 17, 20, 17); // one pixel, row 17 of the band 16..23
		expect(static_cast<int>(store[2 * 128 + 20])).to_equal(0xFD);
		c.clear_area_exact(30, 8, 30, 12); // from the band's top row, which the first-row step leaves to the last-row one
		expect(static_cast<int>(store[1 * 128 + 30])).to_equal(0xE0);
		c.clear_area_exact(40, 11, 40, 15); // to the band's bottom row
		expect(static_cast<int>(store[1 * 128 + 40])).to_equal(0x07);
	});
});

DELUGE_SPEC(canvas_spec, canvas)
