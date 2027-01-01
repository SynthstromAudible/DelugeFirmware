
#include "support/printers/color_printer.h"
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.rows;
import deluge.ui.views.grid.row_composite;

using deluge::ui::gfx::Color;

using namespace deluge::ui::views::grid;
namespace wg = deluge::ui::widgets::grid;

namespace {

constexpr Color kRed{200, 0, 0};
constexpr Color kGreen{0, 200, 0};

/// A row of @p colour whose blur is its own colour, so a note starting within a column shows it plainly.
wg::ClipRowData row_of(Color colour, std::span<const wg::NoteCell> notes) {
	return wg::ClipRowData{.colour = colour, .tail_colour = colour.for_tail(), .blur_colour = colour, .notes = notes};
}

} // namespace

// clang-format off
describe row_composite_v("ui::views::grid::RowComposite", $ {
	it("is black and unoccupied with nothing added", _ {
		const RowComposite c;
		for (size_t x = 0; x < kCompositeColumns; ++x) {
			expect(c.pads()[x]).to_equal(Color{});
			expect(c.occupancy()[x]).to_equal(uint8_t{0});
		}
	});

	it("lays a later row over an earlier one only where the later row has a note", _ {
		const std::array<wg::NoteCell, 1> red{{{.start_col = 2, .len_cols = 4, .starts_within = true, .tail = true}}};
		const std::array<wg::NoteCell, 1> green{{{.start_col = 4, .len_cols = 1, .starts_within = true}}};
		RowComposite c;
		c.add(row_of(kRed, red));
		c.add(row_of(kGreen, green));
		expect(c.pads()[1]).to_equal(Color{});
		expect(c.pads()[2]).to_equal(kRed);
		expect(c.pads()[3]).to_equal(kRed.for_tail());
		expect(c.pads()[4]).to_equal(kGreen);
		expect(c.pads()[5]).to_equal(kRed.for_tail());
		expect(c.pads()[6]).to_equal(Color{});
		expect(c.occupancy()[1]).to_equal(uint8_t{0});
		expect(c.occupancy()[3]).to_equal(RowComposite::kOccupied);
		expect(c.occupancy()[5]).to_equal(RowComposite::kOccupied);
	});

	it("leaves an earlier row's notes where a later row has none at all", _ {
		const std::array<wg::NoteCell, 1> red{{{.start_col = 0, .len_cols = 1, .starts_within = true}}};
		RowComposite c;
		c.add(row_of(kRed, red));
		c.add(row_of(kGreen, {}));
		expect(c.pads()[0]).to_equal(kRed);
	});

	it("greys the columns it is given over any note and occupies them", _ {
		const std::array<wg::NoteCell, 1> red{{{.start_col = 14, .len_cols = 1, .starts_within = true}}};
		RowComposite c;
		c.add(row_of(kRed, red));
		std::bitset<kCompositeColumns> undefined;
		undefined.set(5);
		undefined.set(14);
		undefined.set(15);
		c.grey(undefined);
		expect(c.pads()[5]).to_equal(Color{deluge::ui::gfx::colors::grey});
		expect(c.pads()[14]).to_equal(Color{deluge::ui::gfx::colors::grey});
		expect(c.pads()[15]).to_equal(Color{deluge::ui::gfx::colors::grey});
		expect(c.pads()[4]).to_equal(Color{});
		expect(c.occupancy()[5]).to_equal(RowComposite::kOccupied);
		expect(c.occupancy()[4]).to_equal(uint8_t{0});
	});

	it("draws no playhead it is not given, and one it is", _ {
		RowComposite c;
		wg::ClipRowData data = row_of(kRed, {});
		data.playhead_col = 7;
		c.add(data);
		expect(c.pads()[7]).to_equal(wg::kPlayheadColour);
		expect(c.pads()[6]).to_equal(Color{});
	});
});
// clang-format on

DELUGE_SPEC(views_grid_row_composite_spec, row_composite_v)
