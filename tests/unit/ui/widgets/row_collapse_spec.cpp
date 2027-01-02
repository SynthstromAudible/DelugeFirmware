#include "support/frames.h"

#include "support/printers/color_printer.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.base.numeric.bits;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.row_collapse;

using deluge::ui::gfx::Color;

using namespace deluge::ui;
using namespace deluge::ui::widgets::grid;
namespace uitest = deluge::ui::test;
namespace colors = deluge::ui::gfx::colors;

// The note-row collapse `PadLEDs::renderNoteRowExpandOrCollapse` (`origin/main:src/deluge/hid/led/pad_leds.h`) draws,
// as a component: each step checked against `renderInstrumentClipCollapseAnimation` (in
// `UI_MODE_NOTEROWS_EXPANDING_OR_COLLAPSING`) and the legacy pad compositing transcribed over an image.

namespace {

/// Rows going from every other pad row to the bottom four (entering scale mode) or back, each its own colour, with a
/// black gap in each and a lit mute pad; one more coming in from below the screen; the last three columns grey.
RowCollapse moving_rows(bool spreading) {
	RowCollapse s;
	for (int8_t i = 0; i < 4; ++i) {
		const auto spread = static_cast<int8_t>(i * 2);
		s.moves[i] = spreading ? RowMove{.from = i, .to = spread} : RowMove{.from = spread, .to = i};
		s.rows[i].fill(Color{static_cast<uint8_t>(40 * (i + 1)), 120, 200});
		s.rows[i][static_cast<size_t>(3 + i)] = Color{};
		s.rows[i][16] = Color{static_cast<uint8_t>(10 * i), 200, 30};
	}
	s.moves[4] = RowMove{.from = -2, .to = 5};
	s.rows[4].fill(Color{255, 255, 255});
	s.grey.set(13);
	s.grey.set(14);
	s.grey.set(15);
	begin_row_collapse(s, 1000);
	return s;
}

/// The legacy pad compositing, transcribed with its integer divide: the oracle the widget must match.
Color legacy_draw_square(const Color& squareColour, int32_t intensity, const Color& square, uint8_t* occupancyMask) {
	int32_t modifiedIntensity = intensity;
	int32_t colourRemainingAmount = 65536;
	int32_t maxOldOccupancy = (65536 - modifiedIntensity) >> 10;
	if (*occupancyMask > maxOldOccupancy) {
		colourRemainingAmount = (maxOldOccupancy << 16) / *occupancyMask;
	}
	int32_t newOccupancyMaskValue =
	    static_cast<int32_t>(deluge::base::numeric::rshift_round(*occupancyMask * colourRemainingAmount, 16)
	                         + deluge::base::numeric::rshift_round(modifiedIntensity, 10));
	*occupancyMask = std::min<int32_t>(64, newOccupancyMaskValue);
	return Color::blend2(square, squareColour, colourRemainingAmount, modifiedIntensity);
}

/// `renderInstrumentClipCollapseAnimation(0, kDisplayWidth + 1, progress)` for a note-row collapse, transcribed:
/// `progress` is what `renderNoteRowExpandOrCollapse` passes, 65536 less the transition's.
struct LegacyCollapse {
	std::array<std::array<Color, 18>, 8> image{};
	std::array<std::array<uint8_t, 18>, 8> occupancyMask{};
	void draw(const RowCollapse& s, int32_t progress) {
		for (int32_t row = 0; row < 8; row++) {
			image[row][16] = colors::enabled;
			occupancyMask[row][16] = 64;
		}
		int32_t numAnimatedRows = 0;
		std::array<int32_t, kRowCollapseRows> intensity1Array{};
		std::array<int32_t, kRowCollapseRows> intensity2Array{};
		std::array<int8_t, kRowCollapseRows> newRowPosition1Array{};
		for (int32_t i = 0; i < static_cast<int32_t>(kRowCollapseRows) && s.moves[i]; i++) {
			const int32_t animatedRowGoingFrom = s.moves[i]->from;
			const int32_t animatedRowGoingTo = s.moves[i]->to;
			int32_t newRowPosition =
			    animatedRowGoingFrom * 65536 + (animatedRowGoingTo - animatedRowGoingFrom) * (65536 - progress);
			newRowPosition1Array[i] = static_cast<int8_t>(newRowPosition >> 16);
			intensity2Array[i] = static_cast<uint16_t>(newRowPosition);
			intensity1Array[i] = static_cast<uint16_t>(65535 - intensity2Array[i]);
			numAnimatedRows++;
		}
		const int32_t greyBottom = 0;
		const int32_t greyTop = 8;
		for (int32_t col = 0; col < 17; col++) {
			if (col < 16 && s.grey.test(col)) {
				for (int32_t yDisplay = greyBottom; yDisplay < greyTop; yDisplay++) {
					image[yDisplay][col] = colors::grey;
				}
				continue;
			}
			for (int32_t i = 0; i < numAnimatedRows; i++) {
				if (s.rows[i][col] == Color{}) {
					continue;
				}
				const Color squareColours = s.rows[i][col];
				if (newRowPosition1Array[i] >= 0 && newRowPosition1Array[i] < 8) {
					image[newRowPosition1Array[i]][col] =
					    legacy_draw_square(squareColours, intensity1Array[i], image[newRowPosition1Array[i]][col],
						                   &occupancyMask[newRowPosition1Array[i]][col]);
				}
				if (newRowPosition1Array[i] >= -1 && newRowPosition1Array[i] < 8 - 1) {
					image[newRowPosition1Array[i] + 1][col] =
					    legacy_draw_square(squareColours, intensity2Array[i], image[newRowPosition1Array[i] + 1][col],
						                   &occupancyMask[newRowPosition1Array[i] + 1][col]);
				}
			}
		}
	}
};

/// `getTransitionProgress` after @p ms, on the audio sample clock `recordTransitionBegin` measures it by.
int32_t legacy_progress(uint32_t ms) {
	const uint64_t transitionLength = static_cast<uint64_t>(kRowCollapseMs) * 44;
	return static_cast<int32_t>((static_cast<uint64_t>(ms) * 44 * 65536) / transitionLength);
}

bool matches_legacy(bool spreading) {
	RowCollapse s = moving_rows(spreading);
	for (uint32_t k = 0; k * kRowCollapseStepMs < kRowCollapseMs; ++k) {
		const uint32_t elapsed = k * kRowCollapseStepMs;
		LegacyCollapse legacy;
		legacy.draw(s, 65536 - legacy_progress(elapsed));
		uitest::GridRig r;
		r.begin_tick(1000 + elapsed);
		if (!row_collapse(r.frame, s)) {
			return false;
		}
		for (uint8_t y = 0; y < 8; ++y) {
			for (uint8_t x = 0; x < 18; ++x) {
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
describe row_collapse_grid("ui::widgets::grid::row_collapse", $ {
	it("brings the rows together step by step as renderNoteRowExpandOrCollapse does", _ {
		expect(matches_legacy(false)).to_equal(true);
	});

	it("spreads them apart step by step as it does", _ {
		expect(matches_legacy(true)).to_equal(true);
	});

	it("measures its progress as the sample clock does, to the end", _ {
		for (uint32_t ms = 0; ms <= kRowCollapseMs; ++ms) {
			expect(row_collapse_progress(ms)).to_equal(legacy_progress(ms));
		}
		expect(row_collapse_progress(kRowCollapseMs + 1000)).to_equal(65536);
	});

	it("draws its first step at once, asks for the next a refresh later, and ends when the rows arrive", _ {
		RowCollapse s = moving_rows(false);
		uitest::GridRig r;
		r.begin_tick(1000);
		expect(row_collapse(r.frame, s)).to_equal(true);
		expect(r.gate.next_deadline()).to_equal(std::optional<uint32_t>{1000 + kRowCollapseStepMs});
		expect(r.grid.at(17, 0)).to_equal(Color{});
		r.begin_tick(1000 + kRowCollapseMs);
		expect(row_collapse(r.frame, s)).to_equal(false);
		expect(s.active).to_equal(false);
	});

	it("paints nothing before a collapse begins", _ {
		RowCollapse s;
		uitest::GridRig r;
		r.begin_tick(0);
		expect(row_collapse(r.frame, s)).to_equal(false);
		expect(r.gate.next_deadline().has_value()).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(row_collapse_spec, row_collapse_grid)
