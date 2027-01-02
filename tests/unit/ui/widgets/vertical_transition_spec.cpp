#include "support/frames.h"

#include "support/printers/color_printer.h"
#include <array>
#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.widgets.grid.vertical_transition;

using deluge::ui::gfx::Color;

using namespace deluge::ui;
using namespace deluge::ui::widgets::grid;
using deluge::ui::gfx::grid::PadGrid;
namespace uitest = deluge::ui::test;

// The scroll `PadLEDs::vertical::renderScroll` (`origin/main:src/deluge/hid/led/pad_leds.h`) draws, as a component:
// each step is checked against that function transcribed over an image, step for step, in both directions, sidebar
// included.

namespace {

constexpr auto kGrid = deluge::ui::gfx::grid::kDelugeGrid;
constexpr int32_t kCols = kGrid.cols();
constexpr int32_t kRows = kGrid.rows;

/// A frame with something distinct on every pad, so a step that read the wrong grid or row shows.
PadGrid pattern(uint8_t salt) {
	PadGrid g(kGrid);
	for (uint8_t y = 0; y < kRows; y++) {
		for (uint8_t x = 0; x < kCols; x++) {
			g.set(x, y, Color{static_cast<uint8_t>(12 * x + salt), static_cast<uint8_t>(30 * y), salt});
		}
	}
	return g;
}

/// `vertical::renderScroll`, transcribed: `image` starts as what the pads showed, `store` holds the new view, and each
/// call is one step of `squaresScrolled`.
struct LegacyScroll {
	std::array<std::array<Color, kCols>, kRows> image{};
	std::array<std::array<Color, kCols>, kRows> store{};
	int32_t direction = 1;
	int32_t squaresScrolled = 0;
	void step() {
		squaresScrolled++;
		const int32_t copyRow = (direction > 0) ? squaresScrolled - 1 : kRows - squaresScrolled;
		const int32_t endSquare = (direction > 0) ? kRows - 1 : 0;
		if (direction > 0) {
			for (int32_t y = 0; y < kRows - 1; y++) {
				image[y] = image[y + 1];
			}
		}
		else {
			for (int32_t y = kRows - 1; y > 0; y--) {
				image[y] = image[y - 1];
			}
		}
		image[endSquare] = store[copyRow];
	}
};

/// Run the widget against the transcription for every step of one direction.
bool matches_legacy(int8_t direction) {
	const PadGrid from = pattern(1);
	const PadGrid to = pattern(77);
	LegacyScroll legacy;
	legacy.direction = direction;
	for (uint8_t y = 0; y < kRows; y++) {
		for (uint8_t x = 0; x < kCols; x++) {
			legacy.image[y][x] = from.at(x, y);
			legacy.store[y][x] = to.at(x, y);
		}
	}
	VerticalTransition s;
	begin_vertical(s, from, direction, 1000) = to;
	for (int32_t k = 1; k < kRows; k++) {
		legacy.step();
		uitest::GridRig r;
		r.begin_tick(1000 + static_cast<uint32_t>(k - 1) * kVerticalScrollStepMs);
		if (!vertical_transition(r.frame, s)) {
			return false;
		}
		for (uint8_t y = 0; y < kRows; y++) {
			for (uint8_t x = 0; x < kCols; x++) {
				if (!(r.grid.at(x, y) == legacy.image[y][x])) {
					return false;
				}
			}
		}
	}
	return true;
}

} // namespace

// clang-format off
describe vertical_transition_grid("ui::widgets::grid::vertical_transition", $ {
	it("slides the view down one row a step, the new one in from the top, as renderScroll does", _ {
		expect(matches_legacy(1)).to_equal(true);
	});

	it("slides the view up one row a step, the new one in from the bottom, as renderScroll does", _ {
		expect(matches_legacy(-1)).to_equal(true);
	});

	it("draws its first step at once, asks for the next a step later, and ends with the eighth", _ {
		VerticalTransition s;
		uitest::GridRig r;
		r.begin_tick(500);
		begin_vertical(s, pattern(1), 1, 500) = pattern(77);
		expect(vertical_transition(r.frame, s)).to_equal(true);
		expect(r.gate.next_deadline()).to_equal(std::optional<uint32_t>{500 + kVerticalScrollStepMs});
		r.begin_tick(500 + 6 * kVerticalScrollStepMs);
		expect(vertical_transition(r.frame, s)).to_equal(true);
		r.begin_tick(500 + 7 * kVerticalScrollStepMs);
		expect(vertical_transition(r.frame, s)).to_equal(false);
		expect(s.active).to_equal(false);
	});

	it("paints nothing before a scroll begins", _ {
		VerticalTransition s;
		uitest::GridRig r;
		r.begin_tick(0);
		expect(vertical_transition(r.frame, s)).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(vertical_transition_spec, vertical_transition_grid)
