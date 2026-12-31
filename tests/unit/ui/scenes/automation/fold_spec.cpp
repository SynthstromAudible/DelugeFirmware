#include "ui/scenes/automation/fold.h"
#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/velocity_edits.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.row_colour;

using deluge::ui::gfx::Color;

using namespace deluge::ui::scenes::automation;
namespace bind = deluge::ui::scenes::bind;
namespace grid = deluge::ui::widgets::grid;

namespace {

/// @brief A head, blurred square or tail of @p highest in a row of colour index @p hue.
bind::FoldBar bar(bind::SquareKind kind, uint8_t highest, int32_t hue) {
	return {.x = 0, .kind = kind, .highest = highest, .hue_index = hue};
}

/// @brief Whether pad @p y of @p column shows @p colour.
bool shows(const FoldColumn& column, uint8_t y, Color colour) {
	const std::optional<Color> pad = column.pad(y);
	return pad.has_value() && *pad == colour;
}

/// @brief The colour indices of a red row and a blue row: hue 0 and hue 128.
constexpr int32_t kRed = 0;
constexpr int32_t kBlue = -48;

} // namespace

// clang-format off
describe fold_row_colour("automation fold row colour", ${
	it("names the clip screens' hue, index * -8 / 3 truncated, over every index a row reaches", _ {
		int wrong = 0;
		for (int32_t index = -4096; index <= 4096; ++index) {
			wrong += grid::row_hue(index) != index * -8 / 3 ? 1 : 0;
		}
		expect(wrong).to_equal(0);
		expect(grid::row_hue(-48)).to_equal(128);
		expect(grid::row_hue(1)).to_equal(-2);
		expect(grid::row_hue(-1)).to_equal(2);
	});

	it("draws a row in Color::from_hue of its hue", _ {
		for (const int32_t index : {0, 5, -7, 64, 300}) {
			expect(grid::note_row_colour(index)).to_equal(Color::from_hue(index * -8 / 3), std::format("index {}", index));
		}
	});
});

describe fold_average("automation fold colour average", ${
	it("truncates every channel sum a column can hold, for every count of rows", _ {
		int wrong = 0;
		for (uint32_t count = 1; count <= 256; ++count) {
			for (uint32_t sum = 0; sum <= 255 * count; ++sum) {
				wrong += detail::floor_ratio(sum, count) != sum / count ? 1 : 0;
			}
		}
		expect(wrong).to_equal(0);
	});
});

describe fold_column("automation FoldColumn", ${
	it("gives the lower bar the pads it reaches and the higher bar the pads above, the rest black", _ {
		FoldColumn column;
		column.add(bar(bind::SquareKind::Head, 40, kRed));
		column.add(bar(bind::SquareKind::Head, 80, kBlue));
		const Color red = grid::note_row_colour(kRed);
		const Color blue = grid::note_row_colour(kBlue);
		for (const uint8_t y : {0, 1, 2}) {
			expect(shows(column, y, red)).to_be_true(std::format("pad {} the 40 bar's", y));
		}
		for (const uint8_t y : {3, 4}) {
			expect(shows(column, y, blue)).to_be_true(std::format("pad {} the 80 bar's", y));
		}
		for (const uint8_t y : {5, 6, 7}) {
			expect(column.pad(y).has_value()).to_be_false(std::format("pad {} black", y));
		}
		expect(column.step_velocity()).to_equal(std::optional<uint8_t>{80});
	});

	it("averages the colours of bars at the same velocity, truncating", _ {
		FoldColumn column;
		column.add(bar(bind::SquareKind::Head, 73, kRed));
		column.add(bar(bind::SquareKind::Head, 73, kBlue));
		const Color red = grid::note_row_colour(kRed);
		const Color blue = grid::note_row_colour(kBlue);
		expect(red).to_equal(Color{255, 0, 0}, "hue 0 is red");
		expect(blue).to_equal(Color{0, 0, 255}, "hue 128 is blue");
		for (uint8_t y = 0; y <= 4; ++y) {
			expect(shows(column, y, Color{127, 0, 127})).to_be_true(std::format("pad {} the average", y));
		}
		expect(column.pad(5).has_value()).to_be_false();
		expect(column.step_velocity()).to_equal(std::optional<uint8_t>{73});
	});

	it("averages three rows at the same velocity", _ {
		FoldColumn column;
		for (const int32_t hue : {kRed, kBlue, -24}) {
			column.add(bar(bind::SquareKind::Head, 20, hue));
		}
		const Color a = grid::note_row_colour(kRed);
		const Color b = grid::note_row_colour(kBlue);
		const Color c = grid::note_row_colour(-24);
		const Color average{static_cast<uint8_t>((a.r + b.r + c.r) / 3), static_cast<uint8_t>((a.g + b.g + c.g) / 3),
		                  static_cast<uint8_t>((a.b + b.b + c.b) / 3)};
		expect(shows(column, 0, average)).to_be_true();
		expect(shows(column, 1, average)).to_be_true();
		expect(column.pad(2).has_value()).to_be_false();
	});

	it("hides a tail behind a note starting in the column, before or after it", _ {
		FoldColumn after;
		after.add(bar(bind::SquareKind::Head, 40, kRed));
		after.add(bar(bind::SquareKind::Tail, 100, kBlue));
		FoldColumn before;
		before.add(bar(bind::SquareKind::Tail, 100, kBlue));
		before.add(bar(bind::SquareKind::Head, 40, kRed));
		for (const FoldColumn* column : {&after, &before}) {
			expect(shows(*column, 0, grid::note_row_colour(kRed))).to_be_true();
			expect(column->pad(3).has_value()).to_be_false("no tail above the head");
			expect(column->step_velocity()).to_equal(std::optional<uint8_t>{40});
		}
	});

	it("draws a column of tails among themselves in tail colours, nothing to press", _ {
		FoldColumn column;
		column.add(bar(bind::SquareKind::Tail, 30, kRed));
		column.add(bar(bind::SquareKind::Tail, 100, kBlue));
		expect(shows(column, 0, grid::note_row_colour(kRed).for_tail())).to_be_true();
		expect(shows(column, 3, grid::note_row_colour(kBlue).for_tail())).to_be_true();
		expect(column.step_velocity().has_value()).to_be_false();
	});

	it("draws a blurred square in its row's blur colour", _ {
		FoldColumn column;
		column.add(bar(bind::SquareKind::Blurred, 60, kBlue));
		expect(shows(column, 0, grid::note_row_colour(kBlue).for_blur())).to_be_true();
		expect(column.step_velocity()).to_equal(std::optional<uint8_t>{60});
	});

	it("shows nothing and takes no press with no bar", _ {
		FoldColumn column;
		column.add(bar(bind::SquareKind::None, 0, kRed));
		expect(column.pad(0).has_value()).to_be_false();
		expect(column.step_velocity().has_value()).to_be_false();
	});
});

describe fold_edits("automation fold ramp and scale", ${
	// `main`'s `velocity_edit::Ramp::forEachStep` and `setRelativeVelocityInRows` on these literal inputs.
	it("ramps four step columns from 20 to 100 as main does", _ {
		const VelocityRamp ramp{2, 20, 9, 100};
		std::vector<int> got;
		for (size_t i = 0; i < 4; ++i) {
			got.push_back(ramp.at(i, 4));
		}
		expect(got).to_equal(std::vector<int>{20, 47, 73, 100});
	});

	it("scales a column of 40 and 80 so its highest takes 120, as main does", _ {
		const std::array<uint8_t, 2> column{40, 80};
		const RelativeScale scale = scale_relative(column, 120);
		expect(static_cast<int>(scale(40))).to_equal(60);
		expect(static_cast<int>(scale(80))).to_equal(120);
		// A press on row 6 (110) over the same column: 1.375.
		const RelativeScale row6 = scale_relative(column, velocity_for_row(6));
		expect(static_cast<int>(row6(40))).to_equal(55);
		expect(static_cast<int>(row6(80))).to_equal(110);
	});
});
// clang-format on

DELUGE_SPEC(fold_spec, fold_row_colour, fold_average, fold_column, fold_edits)
