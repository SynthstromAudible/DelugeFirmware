#include "support/frames.h"

#include "support/printers/color_printer.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <span>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;
import deluge.ui.widgets.grid.accidental_rows;
import deluge.ui.widgets.grid.rows;

using deluge::ui::gfx::Color;

using namespace deluge::ui::widgets::grid;
namespace uitest = deluge::ui::test;

// The wash is pinned against main's own expression, transcribed here (`accidentalColour`, in main's accidental
// rows), so the widget's division-free arithmetic is never compared with itself.

// clang-format off
describe accidental_rows_w("ui::widgets::grid::accidental_row", $ {
	it("washes a row colour as main does: averaged with its own grey, then three quarters", _ {
		const auto mains = [](Color c) {
			const Color grey = Color::monochrome((c.r + c.g + c.b) / 3);
			return Color::average(c, grey).adjust_fractional(3, 4);
		};
		for (int32_t sum = 0; sum <= 765; sum++) {
			const Color c{static_cast<uint8_t>(std::min(sum, 255)), static_cast<uint8_t>(std::clamp(sum - 255, 0, 255)),
			            static_cast<uint8_t>(std::clamp(sum - 510, 0, 255))};
			expect(accidental_colour(c)).to_equal(mains(c));
		}
	});

	it("takes the channel mean as main's division does, for every sum", _ {
		for (uint32_t sum = 0; sum <= 765; sum++) {
			expect((sum * 21846) >> 16).to_equal(sum / 3);
		}
	});

	it("draws the hidden notes washed out and leaves the row's own columns", _ {
		uitest::GridRig r;
		const std::array<NoteCell, 1> own{{{.start_col = 2, .len_cols = 1, .velocity = 127}}};
		ClipRowData row{.colour = Color{200, 40, 120}, .tail_colour = Color{100, 20, 60}, .blur_colour = Color{60, 10, 40},
		                .notes = own};
		(void)clip_row(r.frame, 3, row);
		const Color own_pad = r.grid.at(2, 3);
		const std::array<NoteCell, 2> hidden{{{.start_col = 2, .len_cols = 1, .velocity = 127},
		                                      {.start_col = 6, .len_cols = 2, .velocity = 127}}};
		const std::span<const NoteCell> hidden_span{hidden};
		AccidentalRow d{.colour = row.colour,
		                .tails = true,
		                .rows = std::span{&hidden_span, 1},
		                .own = std::bitset<16>{1u << 2}};
		accidental_row(r.frame, 3, d);
		expect(r.grid.at(2, 3)).to_equal(own_pad);
		expect(r.grid.at(2, 3)).not_().to_equal(accidental_colour(row.colour));
		expect(r.grid.at(6, 3))
		    .to_equal(accidental_colour(row.colour).adjust_fractional((65 + 127 + 63) << 8, 255 << 8));
		expect(r.grid.at(7, 3)).to_equal(accidental_colour(row.colour).for_tail());
		expect_golden(self, "ui/widgets/grid/accidental_row.state", r.state());
	});

	it("draws no tail when tails are off, and a blurred start in the blur colour", _ {
		uitest::GridRig r;
		const std::array<NoteCell, 1> hidden{{{.start_col = 4, .len_cols = 3, .starts_within = true}}};
		const std::span<const NoteCell> hidden_span{hidden};
		accidental_row(r.frame, 1, {.colour = Color{10, 200, 60}, .tails = false, .rows = std::span{&hidden_span, 1}});
		expect(r.grid.at(4, 1)).to_equal(accidental_colour(Color{10, 200, 60}).for_blur());
		expect(r.grid.at(5, 1)).to_equal(Color{});
	});

	it("shows only the tail of a note that began left of the window, and never touches the sidebar", _ {
		uitest::GridRig r;
		const std::array<NoteCell, 1> hidden{{{.start_col = -2, .len_cols = 4, .velocity = 90}}};
		const std::span<const NoteCell> hidden_span{hidden};
		accidental_row(r.frame, 0, {.colour = Color{200, 40, 120}, .tails = true, .rows = std::span{&hidden_span, 1}});
		expect(r.grid.at(0, 0)).to_equal(accidental_colour(Color{200, 40, 120}).for_tail());
		expect(r.grid.at(1, 0)).to_equal(accidental_colour(Color{200, 40, 120}).for_tail());
		expect(r.grid.at(2, 0)).to_equal(Color{});
		expect(r.grid.at(16, 0)).to_equal(Color{});
	});

	it("lets the first hidden row to claim a column keep it", _ {
		uitest::GridRig r;
		const Color c{200, 40, 120};
		// Row one's tail crosses column 5; row two starts there and must not beat it.
		const std::array<NoteCell, 1> first{{{.start_col = 3, .len_cols = 4, .velocity = 127}}};
		const std::array<NoteCell, 1> second{{{.start_col = 5, .len_cols = 1, .velocity = 127}}};
		const std::array<std::span<const NoteCell>, 2> rows{std::span<const NoteCell>{first},
		                                                    std::span<const NoteCell>{second}};
		accidental_row(r.frame, 2, {.colour = c, .tails = true, .rows = rows});
		expect(r.grid.at(5, 2)).to_equal(accidental_colour(c).for_tail());
		expect(r.grid.at(3, 2)).to_equal(accidental_colour(c).adjust_fractional((65 + 127 + 63) << 8, 255 << 8));
	});
});
// clang-format on

DELUGE_SPEC(accidental_rows_spec, accidental_rows_w)
