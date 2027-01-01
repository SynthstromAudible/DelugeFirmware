#include "unit/ui/widgets/support/frames.h"

#include "support/printers/color_printer.h"
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <span>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.rows;
import deluge.ui.views.grid.note_grid;

using deluge::ui::gfx::Color;

using namespace deluge::ui::views::grid;
using deluge::ui::widgets::grid::ClipRowData;
using deluge::ui::widgets::grid::NoteCell;
using deluge::ui::widgets::grid::TickColour;
using deluge::ui::widgets::grid::TickSquare;
namespace colors = deluge::ui::gfx::colors;
namespace uitest = deluge::ui::test;

// Expected pads are main's own expressions (`NoteRow::renderRow`, `Clip::drawUndefinedArea`,
// `InstrumentClipView::render_selected_square_pulse`,
// `PadLEDs::prepareColour` (`origin/main:src/deluge/hid/led/pad_leds.h`)) written out here, so the view is never
// compared with itself.

namespace {

constexpr Color kGreen{30, 160, 90};
constexpr Color kBlue{40, 60, 220};
constexpr Color kAmber{220, 120, 20};

/// @brief A row's colour triple, as every caller of `NoteRow::renderRow` derives it.
ClipRowData row_of(Color colour, std::span<const NoteCell> notes) {
	return {.colour = colour, .tail_colour = colour.for_tail(), .blur_colour = colour.for_blur(), .notes = notes};
}

/// @brief `renderRow`'s start colour for a note on its square's start.
Color start_colour(Color colour, int32_t v) {
	return colour.adjust_fractional(static_cast<uint16_t>((65 + v + (v / 2)) << 8), static_cast<uint16_t>(255 << 8));
}

/// @brief A synth's three rows: a long note on row 1, a tail wrapping in from the loop's end and a note starting
///        inside its square on row 3, and a short note on row 5.
struct SynthRows {
	std::array<NoteCell, 2> r1{{{.start_col = 2, .len_cols = 3, .velocity = 100, .tail = true},
	                            {.start_col = 9, .len_cols = 1, .velocity = 40, .tail = true}}};
	std::array<NoteCell, 2> r3{{{.start_col = -2, .len_cols = 4, .velocity = 90, .tail = true},
	                            {.start_col = 6, .len_cols = 1, .velocity = 90, .starts_within = true, .tail = true}}};
	std::array<NoteCell, 1> r5{{{.start_col = 12, .len_cols = 2, .velocity = 127, .tail = true}}};

	NoteGrid grid() const {
		NoteGrid d;
		d.rows[1].row = row_of(kGreen, r1);
		d.rows[3].row = row_of(kBlue, r3);
		d.rows[5].row = row_of(kAmber, r5);
		return d;
	}
};

} // namespace

// clang-format off
describe note_grid_v("ui::views::grid::note_grid", $ {
	it("draws a synth's rows: starts by velocity, tails, a tail wrapping in, a blurred square, black elsewhere", _ {
		const SynthRows s;
		uitest::GridRig r;
		for (int32_t y = 0; y < 8; y++) {
			for (int32_t x = 0; x < 18; x++) {
				(void)r.frame.pad(x, y, colors::red);
			}
		}
		note_grid(r.frame, s.grid());
		expect(r.grid.at(2, 1)).to_equal(start_colour(kGreen, 100));
		expect(r.grid.at(3, 1)).to_equal(kGreen.for_tail());
		expect(r.grid.at(4, 1)).to_equal(kGreen.for_tail());
		expect(r.grid.at(5, 1)).to_equal(Color{});
		expect(r.grid.at(9, 1)).to_equal(start_colour(kGreen, 40));
		expect(r.grid.at(0, 3)).to_equal(kBlue.for_tail());
		expect(r.grid.at(1, 3)).to_equal(kBlue.for_tail());
		expect(r.grid.at(2, 3)).to_equal(Color{});
		expect(r.grid.at(6, 3)).to_equal(kBlue.for_blur());
		expect(r.grid.at(12, 5)).to_equal(start_colour(kAmber, 127));
		expect(r.grid.at(13, 5)).to_equal(kAmber.for_tail());
		// An empty row is cleared; the sidebar is not the view's.
		expect(r.grid.at(7, 0)).to_equal(Color{});
		expect(r.grid.at(16, 0)).to_equal(Color{colors::red});
		expect(r.grid.at(17, 7)).to_equal(Color{colors::red});
		expect_golden(self, "ui/views/grid/note_grid_synth.state", r.state());
	});

	it("draws a kit's rows with a muted row's tick square in the muted colour over the notes", _ {
		const std::array<NoteCell, 2> kick{{{.start_col = 0, .len_cols = 1, .velocity = 127},
		                                    {.start_col = 8, .len_cols = 1, .velocity = 127}}};
		const std::array<NoteCell, 1> snare{{{.start_col = 4, .len_cols = 1, .velocity = 80}}};
		const std::array<NoteCell, 2> hat{{{.start_col = 4, .len_cols = 1, .velocity = 60},
		                                   {.start_col = 6, .len_cols = 1, .velocity = 60}}};
		NoteGrid d;
		d.rows[0].row = row_of(kAmber, kick);
		d.rows[1].row = row_of(kBlue, snare);
		d.rows[2].row = row_of(kGreen, hat);
		d.show_ticks = true;
		d.muted_tick = colors::yellow_orange;
		for (int32_t y = 0; y < 8; y++) {
			d.ticks[y] = TickSquare{.col = 4, .colour = TickColour::Normal};
		}
		d.ticks[1].colour = TickColour::Muted;
		uitest::GridRig r;
		note_grid(r.frame, d);
		expect(r.grid.at(0, 0)).to_equal(start_colour(kAmber, 127));
		expect(r.grid.at(8, 0)).to_equal(start_colour(kAmber, 127));
		expect(r.grid.at(6, 2)).to_equal(start_colour(kGreen, 60));
		// The tick square beats the note under it, and is drawn on the empty rows too.
		expect(r.grid.at(4, 0)).to_equal(Color{130, 120, 130});
		expect(r.grid.at(4, 1)).to_equal(Color{colors::yellow_orange});
		expect(r.grid.at(4, 2)).to_equal(Color{130, 120, 130});
		expect(r.grid.at(4, 7)).to_equal(Color{130, 120, 130});
		expect_golden(self, "ui/views/grid/note_grid_kit_ticks.state", r.state());
	});

	it("leaves the tick squares off while show_ticks is false", _ {
		NoteGrid d;
		d.ticks[3] = TickSquare{.col = 5, .colour = TickColour::Red};
		uitest::GridRig r;
		note_grid(r.frame, d);
		expect(r.grid.at(5, 3)).to_equal(Color{});
	});

	it("draws the accidentals washed out on an in-scale row, off the row's own columns", _ {
		const std::array<NoteCell, 1> own{{{.start_col = 3, .len_cols = 2, .velocity = 127, .tail = true}}};
		// The lower hidden pitch's note overlaps the row's own tail; the upper one starts inside its square.
		const std::array<NoteCell, 2> low{{{.start_col = 4, .len_cols = 3, .velocity = 127, .tail = true},
		                                   {.start_col = 10, .len_cols = 1, .velocity = 127, .tail = true}}};
		const std::array<NoteCell, 1> high{{{.start_col = 6, .len_cols = 2, .velocity = 50, .starts_within = true,
		                                     .tail = true}}};
		const std::array<std::span<const NoteCell>, 2> hidden{std::span<const NoteCell>{low},
		                                                      std::span<const NoteCell>{high}};
		NoteGrid d;
		d.rows[4].row = row_of(kGreen, own);
		d.rows[4].hidden = hidden;
		uitest::GridRig r;
		note_grid(r.frame, d);
		// Main's wash: the row colour averaged with its grey, three quarters of it.
		const Color grey = Color::monochrome((kGreen.r + kGreen.g + kGreen.b) / 3);
		const Color wash = Color::average(kGreen, grey).adjust_fractional(3, 4);
		expect(r.grid.at(3, 4)).to_equal(start_colour(kGreen, 127));
		expect(r.grid.at(4, 4)).to_equal(kGreen.for_tail());
		expect(r.grid.at(5, 4)).to_equal(wash.for_tail());
		expect(r.grid.at(6, 4)).to_equal(wash.for_tail());
		expect(r.grid.at(7, 4)).to_equal(wash.for_tail());
		expect(r.grid.at(10, 4)).to_equal(start_colour(wash, 127));
		expect(r.grid.at(11, 4)).to_equal(Color{});
		expect_golden(self, "ui/views/grid/note_grid_accidentals.state", r.state());
	});

	it("draws the accidentals without tails when the clip has none", _ {
		const std::array<NoteCell, 1> low{{{.start_col = 4, .len_cols = 3, .velocity = 127, .tail = true}}};
		const std::array<std::span<const NoteCell>, 1> hidden{std::span<const NoteCell>{low}};
		NoteGrid d;
		d.rows[2].row = row_of(kBlue, {});
		d.rows[2].hidden = hidden;
		d.rows[2].hidden_tails = false;
		uitest::GridRig r;
		note_grid(r.frame, d);
		expect(r.grid.at(4, 2)).not_().to_equal(Color{});
		expect(r.grid.at(5, 2)).to_equal(Color{});
	});

	it("greys the undefined area over notes, accidentals and empty rows", _ {
		const SynthRows s;
		NoteGrid d = s.grid();
		std::bitset<16> past_end;
		for (size_t x = 10; x < 16; x++) {
			past_end.set(x);
		}
		for (auto& row : d.rows) {
			row.undefined = past_end;
		}
		// A row with its own, shorter length, and a square triplets leave empty.
		d.rows[1].undefined = past_end | std::bitset<16>{0b1111'1100'0000} | std::bitset<16>{1u << 3};
		uitest::GridRig r;
		note_grid(r.frame, d);
		expect(r.grid.at(12, 5)).to_equal(Color{colors::grey});
		expect(r.grid.at(13, 5)).to_equal(Color{colors::grey});
		expect(r.grid.at(9, 1)).to_equal(Color{colors::grey});
		expect(r.grid.at(3, 1)).to_equal(Color{colors::grey});
		expect(r.grid.at(2, 1)).to_equal(start_colour(kGreen, 100));
		expect(r.grid.at(15, 0)).to_equal(Color{colors::grey});
		expect(r.grid.at(9, 0)).to_equal(Color{});
		expect(r.grid.at(16, 0)).to_equal(Color{});
		expect_golden(self, "ui/views/grid/note_grid_undefined.state", r.state());
	});

	it("pulses the selected notes' squares from the pad as drawn, at three progresses", _ {
		const SynthRows s;
		for (const int32_t progress : {1, 18000, 39300}) {
			NoteGrid d = s.grid();
			d.pulse[1].set(2);
			d.pulse[1].set(5);
			d.pulse_progress = progress;
			uitest::GridRig r;
			note_grid(r.frame, d);
			const auto pulse = [&](Color base) {
				return Color::blend(base.adjust(255, 3), kGreen.for_blur(), static_cast<uint16_t>(65536 - progress));
			};
			expect(r.grid.at(2, 1)).to_equal(pulse(start_colour(kGreen, 100)));
			expect(r.grid.at(5, 1)).to_equal(pulse(Color{}));
			expect(r.grid.at(3, 1)).to_equal(kGreen.for_tail());
			if (progress == 18000) {
				expect_golden(self, "ui/views/grid/note_grid_pulse.state", r.state());
			}
		}
	});

	it("dims a red row's pulse further, as main does", _ {
		const std::array<NoteCell, 1> n{{{.start_col = 7, .len_cols = 1, .velocity = 127}}};
		NoteGrid d;
		d.rows[6].row = row_of(colors::red, n);
		d.pulse[6].set(7);
		d.pulse_progress = 30000;
		uitest::GridRig r;
		note_grid(r.frame, d);
		const Color base = start_colour(colors::red, 127);
		expect(r.grid.at(7, 6))
		    .to_equal(Color::blend(base.adjust(255, 4), Color{colors::red}.for_blur(), static_cast<uint16_t>(65536 - 30000)));
	});

	it("draws the note editor's held pads in the row's blur colour and pulses nothing while one is held", _ {
		const SynthRows s;
		NoteGrid d = s.grid();
		d.held[5].set(12);
		d.pulse[1].set(2);
		d.pulse_progress = 18000;
		uitest::GridRig r;
		note_grid(r.frame, d);
		expect(r.grid.at(12, 5)).to_equal(kAmber.for_blur());
		expect(r.grid.at(2, 1)).to_equal(start_colour(kGreen, 100));
	});
});
// clang-format on

DELUGE_SPEC(views_grid_note_grid_spec, note_grid_v)
