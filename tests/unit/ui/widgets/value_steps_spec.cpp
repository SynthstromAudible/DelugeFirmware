/// @file
/// @brief The value editors' turn arithmetic (`ui/widgets/oled/value_steps.cppm`), from the editors' own turn cases:
///        what a select turn (and the decimal's and range's horizontal tick) does to a value with no frame at all.

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.oled.value_steps;

using namespace deluge::ui::widgets::oled;

// clang-format off
describe value_steps("ui::widgets::oled::value_steps", ${
	it("scales a select turn by 5 while SHIFT is held", _ {
		expect(select_offset(1, false)).to_equal(1);
		expect(select_offset(-2, true)).to_equal(-10);
	});

	it("adds an integer's steps and clamps to the range", _ {
		expect(step_int(125, 3, Range{.min = 1, .max = 127})).to_equal(127);
		expect(step_int(127, 3, Range{.min = 1, .max = 127})).to_equal(127);   // a detent into a clamped end
		expect(step_int(1, -3, Range{.min = 1, .max = 127})).to_equal(1);
		expect(step_int(10, select_offset(1, true), Range{.min = 0, .max = 100, .step = 1})).to_equal(15);
		expect(step_int(10, 2, Range{.min = 0, .max = 100, .step = 5})).to_equal(20);
		expect(step_int(10, 2, Range{.min = 0, .max = 100, .step = 0})).to_equal(12);  // a zero step reads as 1
		expect(step_int(INT32_MAX - 1, 5, Range{.min = 0, .max = INT32_MAX})).to_equal(INT32_MAX);
	});

	it("moves a decimal by 10^edit_pos per detent and clamps", _ {
		expect(step_decimal(100, 2, Range{.min = 0, .max = 9999}, 1, false)).to_equal(120);
		expect(step_decimal(120, 127, Range{.min = 0, .max = 9999}, 3, false)).to_equal(9999);
		expect(step_decimal(5, 0, Range{.min = 10, .max = 20}, 0, false)).to_equal(5);  // no turn: no clamp either
	});

	it("steps a cable strength in hundredths: 10^place a detent, five times that under SHIFT", _ {
		expect(step_decimal(2200, 1, Range{.min = -5000, .max = 5000}, 2, false)).to_equal(2300);
		expect(step_decimal(2300, select_offset(1, true), Range{.min = -5000, .max = 5000}, 2, false)).to_equal(2800);
		expect(int32_t{step_decimal_place(3, -1, Range{.min = -5000, .max = 5000})}).to_equal(3); // 10000 > 5000
		expect(int32_t{step_decimal_place(2, -1, Range{.min = -5000, .max = 5000})}).to_equal(3);
	});

	it("restarts a decimal's turn up from below zero at minus one step", _ {
		expect(step_decimal(-1, 1, Range{.min = -1, .max = 360}, 1, true)).to_equal(0);
		expect(step_decimal(-1, 1, Range{.min = -1, .max = 360}, 1, false)).to_equal(9);
		expect(step_decimal(-1, -1, Range{.min = -1, .max = 360}, 1, true)).to_equal(-1);
	});

	it("moves the decimal's edit place right to 0 and left while the place above still fits", _ {
		expect(int32_t{step_decimal_place(1, 1, Range{.min = 0, .max = 9999})}).to_equal(0);
		expect(int32_t{step_decimal_place(0, 1, Range{.min = 0, .max = 9999})}).to_equal(0);
		expect(int32_t{step_decimal_place(2, -1, Range{.min = 0, .max = 9999})}).to_equal(3);
		expect(int32_t{step_decimal_place(3, -1, Range{.min = 0, .max = 9999})}).to_equal(3);
		expect(int32_t{step_decimal_place(2, 0, Range{.min = 0, .max = 9999})}).to_equal(2);
	});

	it("clamps an enumeration by default and wraps when asked", _ {
		expect(step_enum(5, 1, 6, false)).to_equal(5);
		expect(step_enum(5, 1, 6, true)).to_equal(0);
		expect(step_enum(4, 1, 5, true)).to_equal(0);
		expect(step_enum(4, 1, 5, false)).to_equal(4);
		expect(step_enum(0, -1, 6, true)).to_equal(5);
		expect(step_enum(4, select_offset(1, true), 6, true)).to_equal(3);
		expect(step_enum(1, select_offset(-1, true), 6, true)).to_equal(2);
		expect(step_enum(1, select_offset(1, true), 8, false)).to_equal(6);
		expect(step_enum(9, 0, 6, false)).to_equal(5);   // an index outside the list is clamped in
		expect(step_enum(3, 1, 0, false)).to_equal(0);
		expect(step_enum(4, select_offset(1, true), 6, false)).to_equal(5);   // the scaled offset clamps
		expect(step_enum(6, select_offset(1, true), 8, false)).to_equal(7);
	});

	it("sets a toggle by the turn's direction rather than flipping it", _ {
		expect(step_toggle(false, 1)).to_be_true();
		expect(step_toggle(true, 1)).to_be_true();
		expect(step_toggle(true, -1)).to_be_false();
		expect(step_toggle(true, 0)).to_be_true();
	});

	it("walks a range's edge exactly as Range::horizontalEncoderAction does", _ {
		expect(static_cast<int>(step_range_edge(RangeEdge::Off, -1))).to_equal(static_cast<int>(RangeEdge::Left));
		expect(static_cast<int>(step_range_edge(RangeEdge::Left, -1))).to_equal(static_cast<int>(RangeEdge::Off));
		expect(static_cast<int>(step_range_edge(RangeEdge::Left, 1))).to_equal(static_cast<int>(RangeEdge::Right));
		expect(static_cast<int>(step_range_edge(RangeEdge::Right, 1))).to_equal(static_cast<int>(RangeEdge::Off));
		expect(static_cast<int>(step_range_edge(RangeEdge::Right, 0))).to_equal(static_cast<int>(RangeEdge::Right));
	});

	it("moves a range's selected edge, pushing the far end with RangeClamp::Push", _ {
		const RangeStepped moved = step_range(3, 9, RangeEdge::Left, 2, Range{.min = 0, .max = 99}, RangeClamp::Push);
		expect(moved.lower).to_equal(5);
		expect(moved.upper).to_equal(9);
		const RangeStepped pushed = step_range(100, 100, RangeEdge::Left, 5, Range{.min = 60, .max = 240}, RangeClamp::Push);
		expect(pushed.lower).to_equal(105);
		expect(pushed.upper).to_equal(105);
		const RangeStepped down = step_range(100, 100, RangeEdge::Right, -5, Range{.min = 60, .max = 240}, RangeClamp::Push);
		expect(down.upper).to_equal(95);
		expect(down.lower).to_equal(95);
		const RangeStepped floor = step_range(60, 240, RangeEdge::Left, -1, Range{.min = 60, .max = 240}, RangeClamp::Push);
		expect(floor.lower).to_equal(60);
	});

	it("bounds each end against the other with RangeClamp::Bound", _ {
		const RangeStepped stuck = step_range(5, 5, RangeEdge::Left, 1, Range{.min = 0, .max = 11}, RangeClamp::Bound);
		expect(stuck.lower).to_equal(5);
		expect(stuck.upper).to_equal(5);
		const RangeStepped up = step_range(2, 9, RangeEdge::Left, 100, Range{.min = 0, .max = 11}, RangeClamp::Bound);
		expect(up.lower).to_equal(9);
		expect(up.upper).to_equal(9);
		const RangeStepped down = step_range(2, 9, RangeEdge::Right, -100, Range{.min = 0, .max = 11}, RangeClamp::Bound);
		expect(down.upper).to_equal(2);
		expect(down.lower).to_equal(2);
	});

	it("moves a coincident range as one with no edge selected, and leaves a split one", _ {
		const RangeStepped one = step_range(100, 100, RangeEdge::Off, 3, Range{.min = 60, .max = 240}, RangeClamp::Push);
		expect(one.lower).to_equal(103);
		expect(one.upper).to_equal(103);
		const RangeStepped split = step_range(90, 150, RangeEdge::Off, 5, Range{.min = 60, .max = 240}, RangeClamp::Push);
		expect(split.lower).to_equal(90);
		expect(split.upper).to_equal(150);
	});
});
// clang-format on

DELUGE_SPEC(value_steps_spec, value_steps)
