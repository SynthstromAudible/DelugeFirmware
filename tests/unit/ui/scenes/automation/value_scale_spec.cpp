#include "ui/gfx/grid/palette.h"
#include "ui/scenes/automation/value_scale.h"
#include "ui/widgets/grid/columns.h"

#include "cppspec.hpp"

#include <cstdint>
#include <optional>

#include "support/spec_main.h"

using namespace deluge::ui::scenes::automation;
namespace grid = deluge::ui::widgets::grid;
namespace colours = deluge::gui::colours;

namespace {

int32_t display_lo(LaneShape s) {
	return s == LaneShape::CABLE_DEPTH ? -128 : 0;
}

} // namespace

// clang-format off
describe value_scale_press("automation::ValueScale presses", ${
	it("gives a single pad its row's value, the top 127 for a MIDI owner", _ {
		expect(press_display(LaneShape::UNIPOLAR, {.y = 0}, false)).to_equal(0);
		expect(press_display(LaneShape::UNIPOLAR, {.y = 3}, false)).to_equal(55);
		expect(press_display(LaneShape::BIPOLAR, {.y = 7}, false)).to_equal(128);
		expect(press_display(LaneShape::BIPOLAR, {.y = 7}, true)).to_equal(127);
		expect(press_display(LaneShape::CABLE_DEPTH, {.y = 4}, false)).to_equal(30);
		expect(press_display(LaneShape::CABLE_DEPTH, {.y = 0}, false)).to_equal(-128);
	});

	it("gives a two-row press the mean of the lower minimum and the upper maximum, rounded down", _ {
		expect(press_display(LaneShape::UNIPOLAR, {.y = 5, .held_y = 2}, false)).to_equal(64);  // (33 + 96) >> 1
		expect(press_display(LaneShape::UNIPOLAR, {.y = 2, .held_y = 5}, false)).to_equal(64);  // either order
		expect(press_display(LaneShape::CABLE_DEPTH, {.y = 1, .held_y = 0}, false)).to_equal(-97); // (-128 + -65) >> 1
	});

	it("offsets every display position by 64 into a knob position", _ {
		for (const auto shape : {LaneShape::UNIPOLAR, LaneShape::BIPOLAR, LaneShape::CABLE_DEPTH}) {
			for (uint8_t y = 0; y < kRows; ++y) {
				expect(press_knob(shape, {.y = y}, false)).to_equal(press_display(shape, {.y = y}, false) - 64);
			}
		}
	});
});

describe value_scale_rows("automation::ValueScale rows lit", ${
	it("lights nothing for a unipolar lane at 0, and from each row's minimum up", _ {
		expect(row_lit(LaneShape::UNIPOLAR, 0, 0)).to_be_false();
		expect(row_lit(LaneShape::UNIPOLAR, 16, 1)).to_be_false();
		expect(row_lit(LaneShape::UNIPOLAR, 17, 1)).to_be_true();
	});

	it("lights a bipolar lane outward from 64 and nothing at it", _ {
		for (uint8_t y = 0; y < kRows; ++y) {
			expect(row_lit(LaneShape::BIPOLAR, 64, y)).to_be_false();
			expect(row_lit(LaneShape::BIPOLAR, 128, y)).to_equal(y >= 4);
			expect(row_lit(LaneShape::BIPOLAR, 0, y)).to_equal(y < 4);
		}
		expect(row_lit(LaneShape::BIPOLAR, 70, 4)).to_be_true();
		expect(row_lit(LaneShape::BIPOLAR, 70, 5)).to_be_false();
	});

	it("lights a cable's depth outward from 0", _ {
		expect(row_lit(LaneShape::CABLE_DEPTH, 0, 4)).to_be_false();
		expect(row_lit(LaneShape::CABLE_DEPTH, 1, 4)).to_be_true();
		expect(row_lit(LaneShape::CABLE_DEPTH, -1, 3)).to_be_true();
	});

	it("agrees with the automation bar for every shape, value and row", _ {
		for (const auto shape : {LaneShape::UNIPOLAR, LaneShape::BIPOLAR, LaneShape::CABLE_DEPTH}) {
			for (int32_t v = display_lo(shape); v <= 128; ++v) {
				const grid::AutomationData d{.knob_pos = v,
				                             .patch_cable = shape == LaneShape::CABLE_DEPTH,
				                             .bipolar = shape != LaneShape::UNIPOLAR,
				                             .automated = true};
				for (uint8_t y = 0; y < kRows; ++y) {
					expect(row_lit(shape, v, y)).to_equal(grid::automation_colour(d, y) != colours::black);
				}
			}
		}
	});
});

describe value_scale_velocity("automation::ValueScale velocities", ${
	it("gives each row its velocity, clamped to 1..127", _ {
		expect(velocity_for_row(0)).to_equal(uint8_t{1});
		expect(velocity_for_row(3)).to_equal(uint8_t{55});
		expect(velocity_for_row(7)).to_equal(uint8_t{127});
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
				    .to_equal(grid::velocity_colour(d, y) != colours::black);
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(value_scale_spec, value_scale_press, value_scale_rows, value_scale_velocity)
