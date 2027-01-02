#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.columns;

using namespace deluge::ui::scenes::automation;
namespace grid = deluge::ui::widgets::grid;
namespace colors = deluge::ui::gfx::colors;

namespace {

int32_t display_lo(LaneShape s) {
	return s == LaneShape::CableDepth ? -128 : 0;
}

/// Whether the widget's bar lights row @p y for a lane of @p shape at @p display.
bool lit(LaneShape shape, int32_t display, uint8_t y) {
	return grid::automation_row_lit(
	    {.knob_pos = display, .patch_cable = shape == LaneShape::CableDepth, .bipolar = shape != LaneShape::Unipolar},
	    y);
}

} // namespace

// clang-format off
describe value_scale_press("automation::ValueScale presses", ${
	// `main`'s `calculateAutomationKnobPosForSinglePadPress` (gui/views/automation/editor_layout/mod_controllable.cpp):
	// `nonPatchCablePadPressValues` for a unipolar or bipolar lane, `patchCablePadPressValues` for a cable's depth, and
	// `calculateAutomationKnobPosForPadPress`'s 127 for 128 on a MIDI clip.
	it("gives a single pad its row's value from main's press tables, the top 127 for a MIDI owner", _ {
		constexpr std::array<int32_t, kRows> kMainPress{0, 18, 37, 55, 73, 91, 110, 128};
		constexpr std::array<int32_t, kRows> kMainMidiPress{0, 18, 37, 55, 73, 91, 110, 127};
		constexpr std::array<int32_t, kRows> kMainCablePress{-128, -90, -60, -30, 30, 60, 90, 128};
		for (uint8_t y = 0; y < kRows; ++y) {
			const std::string row = std::format("row {}", y);
			expect(press_display(LaneShape::Unipolar, {.y = y}, false)).to_equal(kMainPress[y], "unipolar " + row);
			expect(press_display(LaneShape::Bipolar, {.y = y}, false)).to_equal(kMainPress[y], "bipolar " + row);
			expect(press_display(LaneShape::Unipolar, {.y = y}, true)).to_equal(kMainMidiPress[y], "MIDI unipolar " + row);
			expect(press_display(LaneShape::Bipolar, {.y = y}, true)).to_equal(kMainMidiPress[y], "MIDI bipolar " + row);
			expect(press_display(LaneShape::CableDepth, {.y = y}, false)).to_equal(kMainCablePress[y], "cable " + row);
		}
	});

	it("gives a two-row press the mean of the lower minimum and the upper maximum, rounded down", _ {
		expect(press_display(LaneShape::Unipolar, {.y = 5, .held_y = 2}, false)).to_equal(64);  // (33 + 96) >> 1
		expect(press_display(LaneShape::Unipolar, {.y = 2, .held_y = 5}, false)).to_equal(64);  // either order
		expect(press_display(LaneShape::CableDepth, {.y = 1, .held_y = 0}, false)).to_equal(-97); // (-128 + -65) >> 1
	});

	it("offsets every display position by 64 into a knob position", _ {
		for (const auto shape : {LaneShape::Unipolar, LaneShape::Bipolar, LaneShape::CableDepth}) {
			for (uint8_t y = 0; y < kRows; ++y) {
				expect(press_knob(shape, {.y = y}, false)).to_equal(press_display(shape, {.y = y}, false) - 64);
			}
		}
	});
});

describe value_scale_rows("automation::ValueScale rows lit", ${
	// `main`'s `renderAutomationUnipolarSquare` and `renderAutomationBipolarSquare`
	// (gui/views/automation/editor_layout/mod_controllable.cpp): a unipolar row lights from
	// `nonPatchCableMinPadDisplayValues` up, never at 0; a bipolar row above the middle (64, a cable's 0) from its
	// minimum up, below it from its maximum (`nonPatchCableMaxPadDisplayValues`, `patchCableMaxPadDisplayValues`) down,
	// nothing at the middle.
	it("lights each row from main's minimum and maximum tables", _ {
		constexpr std::array<int32_t, kRows> kMainMin{0, 17, 33, 49, 65, 81, 97, 113};
		constexpr std::array<int32_t, kRows> kMainMax{16, 32, 48, 64, 80, 96, 112, 128};
		constexpr std::array<int32_t, kRows> kMainCableMin{-128, -96, -64, -32, 1, 33, 65, 97};
		constexpr std::array<int32_t, kRows> kMainCableMax{-97, -65, -33, -1, 32, 64, 96, 128};
		for (uint8_t y = 0; y < kRows; ++y) {
			const std::string row = std::format("row {}", y);
			// Unipolar: lit at the row's minimum, dark one below it; row 0's minimum is 0, which lights nothing.
			expect(lit(LaneShape::Unipolar, kMainMin[y], y)).to_equal(y > 0, "unipolar at min, " + row);
			expect(lit(LaneShape::Unipolar, kMainMin[y] - 1, y)).to_be_false("unipolar below min, " + row);
			expect(lit(LaneShape::Unipolar, kMainMax[y], y)).to_be_true("unipolar at max, " + row);
		}
		for (uint8_t y = kRows / 2; y < kRows; ++y) {
			const std::string row = std::format("row {}", y);
			expect(lit(LaneShape::Bipolar, kMainMin[y], y)).to_be_true("bipolar at min, " + row);
			expect(lit(LaneShape::Bipolar, kMainMin[y] - 1, y)).to_be_false("bipolar below min, " + row);
			expect(lit(LaneShape::CableDepth, kMainCableMin[y], y)).to_be_true("cable at min, " + row);
			expect(lit(LaneShape::CableDepth, kMainCableMin[y] - 1, y)).to_be_false("cable below min, " + row);
		}
		for (uint8_t y = 0; y < kRows / 2; ++y) {
			const std::string row = std::format("row {}", y);
			// Row 3's maximum is the middle itself, which lights nothing.
			expect(lit(LaneShape::Bipolar, kMainMax[y], y)).to_equal(y < 3, "bipolar at max, " + row);
			expect(lit(LaneShape::Bipolar, kMainMax[y] + 1, y)).to_be_false("bipolar above max, " + row);
			expect(lit(LaneShape::CableDepth, kMainCableMax[y], y)).to_be_true("cable at max, " + row);
			expect(lit(LaneShape::CableDepth, kMainCableMax[y] + 1, y)).to_be_false("cable above max, " + row);
		}
		// The middle lights no row.
		for (uint8_t y = 0; y < kRows; ++y) {
			expect(lit(LaneShape::Bipolar, 64, y)).to_be_false(std::format("bipolar middle, row {}", y));
			expect(lit(LaneShape::CableDepth, 0, y)).to_be_false(std::format("cable middle, row {}", y));
		}
	});

	it("agrees with the automation bar for every shape, value and row", _ {
		for (const auto shape : {LaneShape::Unipolar, LaneShape::Bipolar, LaneShape::CableDepth}) {
			for (int32_t v = display_lo(shape); v <= 128; ++v) {
				const grid::AutomationData d{.knob_pos = v,
				                             .patch_cable = shape == LaneShape::CableDepth,
				                             .bipolar = shape != LaneShape::Unipolar,
				                             .automated = true};
				for (uint8_t y = 0; y < kRows; ++y) {
					expect(lit(shape, v, y)).to_equal(grid::automation_colour(d, y) != colors::black);
				}
			}
		}
	});
});

describe value_scale_velocity("automation::ValueScale velocities", ${
	// `main`'s `velocity_edit::getVelocityFromY` and `velocityReachesY`
	// (gui/views/automation/editor_layout/note/velocity.cpp): `padPressValues` clamped to 1..127, and a velocity reaching
	// a row from `minPadDisplayValues` up.
	it("gives each row main's velocity, and reaches each row from main's minimum", _ {
		constexpr std::array<uint8_t, kRows> kMainVelocity{1, 18, 37, 55, 73, 91, 110, 127};
		constexpr std::array<uint8_t, kRows> kMainMin{0, 17, 33, 49, 65, 81, 97, 113};
		for (uint8_t y = 0; y < kRows; ++y) {
			expect(velocity_for_row(y)).to_equal(kMainVelocity[y], std::format("row {}", y));
			expect(velocity_reaches(kMainMin[y], y)).to_be_true(std::format("at min, row {}", y));
			if (y > 0) {
				expect(velocity_reaches(static_cast<uint8_t>(kMainMin[y] - 1), y))
				    .to_be_false(std::format("below min, row {}", y));
			}
		}
	});

	it("finds the row a velocity shows on, and agrees with the velocity bar", _ {
		expect(row_for_velocity(0)).to_equal(std::optional<uint8_t>{0});
		expect(row_for_velocity(16)).to_equal(std::optional<uint8_t>{0});
		expect(row_for_velocity(17)).to_equal(std::optional<uint8_t>{1});
		expect(row_for_velocity(127)).to_equal(std::optional<uint8_t>{7});
		for (uint16_t v = 0; v <= 127; ++v) {
			const grid::VelocityData d{.velocity = static_cast<uint8_t>(v), .square = grid::NoteSquare::Head};
			for (uint8_t y = 0; y < kRows; ++y) {
				expect(velocity_reaches(static_cast<uint8_t>(v), y))
				    .to_equal(grid::velocity_colour(d, y) != colors::black);
			}
		}
	});
});

// `main`'s `getMiddlePosFromSquare`: a column's start plus half its width, its start alone at a node's width, the sum
// unsigned so a negative width past the clip's end wraps.
describe value_scale_middle("automation column middle", ${
	it("takes the start plus half the width, and the start alone at a node's width", _ {
		expect(deluge::ui::scenes::bind::column_middle(96, 48)).to_equal(120);
		expect(deluge::ui::scenes::bind::column_middle(96, 3)).to_equal(96);
	});

	it("wraps as an unsigned sum when the width is negative past the clip's end", _ {
		const auto wrapped = static_cast<int32_t>(uint32_t{1000} + (static_cast<uint32_t>(-6) >> 1));
		expect(deluge::ui::scenes::bind::column_middle(1000, -6)).to_equal(wrapped);
		expect(wrapped).to_be_less_than(0);
	});
});
// clang-format on

describe value_scale_turn(
    "automation gold-knob turn", $ {
	    it(
	        "clamps a param's lane to -64..its top and a cable's to -192, keeping a value already below", _ {
		        expect(turned_knob(LaneShape::Unipolar, 64, false, 60, 10)).to_equal(64);
		        expect(turned_knob(LaneShape::Unipolar, 63, false, 60, 10)).to_equal(63);
		        expect(turned_knob(LaneShape::Unipolar, 64, false, -60, -10)).to_equal(-64);
		        expect(turned_knob(LaneShape::CableDepth, 64, false, -190, -10)).to_equal(-192);
		        expect(turned_knob(LaneShape::Unipolar, 64, false, -70, -2)).to_equal(-70);
	        });
	    it(
	        "stops a turn across a lane's middle on it when the lane shows it, a cable's at -64 (main #5391)", _ {
		        expect(turned_knob(LaneShape::Bipolar, 64, true, -2, 4)).to_equal(0);
		        expect(turned_knob(LaneShape::Bipolar, 64, true, 2, -4)).to_equal(0);
		        expect(turned_knob(LaneShape::Bipolar, 64, true, 0, 4)).to_equal(4);
		        expect(turned_knob(LaneShape::Bipolar, 64, false, -2, 4)).to_equal(2);
		        expect(turned_knob(LaneShape::CableDepth, 64, true, -66, 4)).to_equal(-64);
	        });
    });

DELUGE_SPEC(value_scale_spec, value_scale_press, value_scale_rows, value_scale_velocity, value_scale_middle,
            value_scale_turn)
