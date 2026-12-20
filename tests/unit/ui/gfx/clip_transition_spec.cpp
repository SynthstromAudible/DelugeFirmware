#include "support/grid_state.h"
#include "tween_oracle.h"
#include "ui/widgets/grid/waveform_collapse.h"
#include <array>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.grid.clip_transition;

using deluge::ui::gfx::Color;
using deluge::ui::widgets::grid::WaveformBar;
using deluge::ui::widgets::grid::WaveformTransition;

using namespace deluge::ui::gfx::grid;

namespace {

constexpr std::array<int32_t, 8> kProgresses = {0, 1, 8192, 16384, 32768, 49152, 65535, 65536};
constexpr Color kPalette[3] = {Color{200, 40, 40}, Color{40, 200, 60}, Color{50, 60, 220}};

/// A lit checkerboard over every row, margins included, with a black gap now and then.
MarginedImage checkerboard_margined() {
	MarginedImage m;
	for (size_t y = 0; y < kMarginedRows; y++) {
		for (size_t x = 0; x < kMarginedCols; x++) {
			if (((x + y) & 1u) != 0 || (x * 7 + y * 3) % 11 == 0) {
				continue;
			}
			m.pads[y][x] = kPalette[(x + 2 * y) % 3];
			m.occupancy[y][x] = 64;
		}
	}
	return m;
}

/// One lit pad on the screen.
MarginedImage single_pad() {
	MarginedImage m;
	m.pads[4][6] = Color{230, 120, 10};
	m.occupancy[4][6] = 64;
	return m;
}

/// Every pad black, half of them occupied: a black pad still draws, darkening what is under it.
MarginedImage black_occupied() {
	MarginedImage m = checkerboard_margined();
	for (size_t y = 0; y < kMarginedRows; y++) {
		for (size_t x = 0; x < kMarginedCols; x++) {
			if ((x + y) % 2 == 1) {
				m.pads[y][x] = Color{};
				m.occupancy[y][x] = 64;
			}
		}
	}
	return m;
}

/// Lit only in the rows off the screen.
MarginedImage margins_only() {
	MarginedImage m;
	for (size_t x = 0; x < kMarginedCols; x++) {
		m.pads[0][x] = kPalette[x % 3];
		m.occupancy[0][x] = 64;
		m.pads[kMarginedRows - 1][x] = kPalette[(x + 1) % 3];
		m.occupancy[kMarginedRows - 1][x] = 40;
	}
	return m;
}

struct LegacyStore {
	Color pads[legacy::kDisplayHeight + 2][legacy::kTotalWidth]{};
	uint8_t occupancy[legacy::kDisplayHeight + 2][legacy::kTotalWidth]{};
};

LegacyStore as_legacy(const MarginedImage& m) {
	LegacyStore s;
	for (size_t y = 0; y < kMarginedRows; y++) {
		for (size_t x = 0; x < kMarginedCols; x++) {
			s.pads[y][x] = m.pads[y][x];
			s.occupancy[y][x] = m.occupancy[y][x];
		}
	}
	return s;
}

std::string frame_text(const PadGrid& g) {
	return grid_to_state(g);
}

std::string frame_text(const legacy::Image image) {
	PadGrid g(kDelugeGrid);
	for (uint8_t y = 0; y < kDelugeGrid.rows; y++) {
		for (uint8_t x = 0; x < kDelugeGrid.cols(); x++) {
			g.set(x, y, image[y][x]);
		}
	}
	return grid_to_state(g);
}

/// A clip collapse of @p rows moving rows toward @p to_row, as session sets one up: the keyboard's from store row 0,
/// the other views' from the row above the screen.
ClipCollapse collapse_to(int16_t to_row, bool keyboard, bool expanding) {
	ClipCollapse c;
	c.rows = keyboard ? 8 : 10;
	for (size_t y = 0; y < c.rows; y++) {
		c.row_to[y] = to_row;
		c.row_from[y] = static_cast<int16_t>(keyboard ? y : static_cast<int32_t>(y) - 1);
	}
	c.expanding = expanding;
	c.mute_colour = Color{10, 220, 90};
	if (keyboard) {
		c.keyboard_section_colour = Color{180, 30, 200};
	}
	return c;
}

legacy::ClipCollapseGlobals globals_of(const ClipCollapse& c) {
	legacy::ClipCollapseGlobals g{};
	for (size_t i = 0; i < c.rows; i++) {
		g.animatedRowGoingFrom[i] = c.row_from[i];
		g.animatedRowGoingTo[i] = c.row_to[i];
	}
	g.numAnimatedRows = c.rows;
	g.expanding = c.expanding;
	g.morphKeyboardSidebar = c.keyboard_section_colour.has_value();
	g.clipMuteSquareColour = c.mute_colour;
	g.clipSectionSquareColour = c.keyboard_section_colour.value_or(Color{});
	g.greyStart = c.grey_start;
	for (int32_t x = 0; x < 16; x++) {
		g.squareDefined[x] = ((c.undefined_cols >> x) & 1u) == 0;
	}
	return g;
}

/// Compare the port's collapse with the oracle's at every progress.
template <typename Self>
void expect_collapse_matches(Self& self, const MarginedImage& from, const ClipCollapse& c) {
	const LegacyStore store = as_legacy(from);
	const legacy::ClipCollapseGlobals g = globals_of(c);
	for (const int32_t p : kProgresses) {
		PadGrid port{kDelugeGrid};
		clip_collapse(from, c, p, port);
		legacy::Image want{};
		legacy::renderClipCollapseFull(store.pads, store.occupancy, g, p, want);
		expect(frame_text(port)).to_equal(frame_text(want));
	}
}

/// A waveform whose columns grow louder to the right, with @p pending columns not yet read.
WaveformTransition waveform(int32_t to_row, bool reversed, uint32_t pending) {
	WaveformTransition w;
	for (int32_t x = 0; x < 16; x++) {
		const int32_t height = (x % 5 + 1) << 22;
		w.columns[x] = WaveformBar{.min24 = -height - (x << 19),
		                           .max24 = height + (x << 20),
		                           .brightness = 20 + x * 14,
		                           .valid = ((pending >> x) & 1u) == 0};
	}
	w.columns[3].min24 = -(5 << 24); // past the screen's bottom
	w.columns[9].max24 = 6 << 24;    // past its top
	w.colour = Color{60, 180, 240};
	w.reversed = reversed;
	w.to_row = to_row;
	return w;
}

legacy::WaveformGlobals globals_of(const WaveformTransition& w) {
	legacy::WaveformGlobals g{};
	for (int32_t x = 0; x < 16; x++) {
		const WaveformBar& bar = w.columns[x];
		g.columns[x] = {
		    .peak = bar.valid, .bottom = bar.min24, .top = bar.max24, .singleSquareBrightness = bar.brightness};
	}
	g.audioClipColour = w.colour;
	g.sampleReversed = w.reversed;
	g.collapseAnimationToWhichRow = static_cast<int8_t>(w.to_row);
	return g;
}

} // namespace

// clang-format off
describe clip_transition("gfx::grid clip transitions", $ {
	context("explode_margined", _ {
		it("explodes a margined image as renderExplodeAnimation does, off-screen rows included", _ {
			struct Origin {
				int32_t x;
				int32_t width;
				int32_t y;
			};
			const std::array<MarginedImage, 4> images{checkerboard_margined(), single_pad(), black_occupied(),
			                                          margins_only()};
			const std::array<Origin, 4> origins{Origin{5 << 16, 1 << 16, 3 << 16}, Origin{0, 1 << 16, 0},
			                                    Origin{12 << 16, (4 << 16) + 0x8000, 7 << 16},
			                                    Origin{(2 << 16) + 0x4000, 9 << 16, 8 << 16}};
			for (const MarginedImage& from : images) {
				const LegacyStore store = as_legacy(from);
				for (const Origin& o : origins) {
					for (const int32_t e : kProgresses) {
						PadGrid port{kDelugeGrid};
						explode_margined(from, e, o.x, o.width, o.y, port);
						legacy::Image want{};
						legacy::renderExplodeAnimation(store.pads, store.occupancy, e, o.x, o.width, o.y, want);
						expect(frame_text(port)).to_equal(frame_text(want));
					}
				}
			}
		});
	});

	context("clip_collapse", _ {
		it("collapses a clip's rows into its session row as renderInstrumentClipCollapseAnimation does", _ {
			for (const int16_t to_row : {int16_t{3}, int16_t{0}, int16_t{7}}) {
				expect_collapse_matches(self, checkerboard_margined(), collapse_to(to_row, false, false));
				expect_collapse_matches(self, checkerboard_margined(), collapse_to(to_row, false, true));
			}
		});

		it("moves rows whose session row is off the screen", _ {
			expect_collapse_matches(self, checkerboard_margined(), collapse_to(-1, false, true));
			expect_collapse_matches(self, checkerboard_margined(), collapse_to(8, false, false));
		});

		it("draws black-but-occupied pads and a lone pad", _ {
			expect_collapse_matches(self, black_occupied(), collapse_to(4, false, true));
			expect_collapse_matches(self, single_pad(), collapse_to(2, false, false));
		});

		it("morphs a keyboard's sidebar into the session colours near the clip's row", _ {
			for (const int16_t to_row : {int16_t{5}, int16_t{-1}}) {
				expect_collapse_matches(self, checkerboard_margined(), collapse_to(to_row, true, true));
				expect_collapse_matches(self, checkerboard_margined(), collapse_to(to_row, true, false));
			}
		});

		it("greys the columns past a short clip's end and those triplets leave undefined", _ {
			ClipCollapse c = collapse_to(3, false, true);
			c.grey_start = 10;
			c.undefined_cols = 0b0000'0010'0100'1000;
			expect_collapse_matches(self, checkerboard_margined(), c);
			c.grey_start = -2;
			c.expanding = false;
			expect_collapse_matches(self, checkerboard_margined(), c);
		});
	});

	context("waveform_collapse", _ {
		it("collapses the waveform as renderAudioClipCollapseAnimation does", _ {
			for (const bool reversed : {false, true}) {
				for (const int32_t to_row : {2, -1, 8}) {
					for (const int32_t grey_start : {16, 11, 0}) {
						WaveformTransition w = waveform(to_row, reversed, 0b0100'0000'0010'0000);
						w.grey_start = grey_start;
						const legacy::WaveformGlobals g = globals_of(w);
						for (const int32_t p : kProgresses) {
							PadGrid port{kDelugeGrid};
							deluge::ui::widgets::grid::waveform_collapse(w, p, port);
							legacy::Image want{};
							legacy::renderAudioClipCollapse(g, grey_start - 1, p, want);
							expect(frame_text(port)).to_equal(frame_text(want));
						}
					}
				}
			}
		});

		it("explodes the waveform as renderAudioClipExplodeAnimation does, its divide passed in", _ {
			for (const bool reversed : {false, true}) {
				for (const uint32_t pending : {0u, 0b0000'0001'0000'0100u}) {
					const WaveformTransition w = waveform(5, reversed, pending);
					const legacy::WaveformGlobals g = globals_of(w);
					for (const int32_t x_start : {0, 7 << 16, 15 << 16}) {
						for (const int32_t width : {1 << 16, (3 << 16) + 0x2000}) {
							for (const int32_t e : kProgresses) {
								const int32_t ratio = static_cast<int32_t>(
								    (uint64_t{16 << 16} << 16)
								    / static_cast<uint64_t>(deluge::ui::widgets::grid::waveform_explode_width(e, width)));
								PadGrid port{kDelugeGrid};
								deluge::ui::widgets::grid::waveform_explode(w, e, x_start, ratio, port);
								legacy::Image want{};
								legacy::renderAudioClipExplode(g, e, x_start, width, want);
								expect(frame_text(port)).to_equal(frame_text(want));
							}
						}
					}
				}
			}
		});
	});
});

DELUGE_SPEC(clip_transition_spec, clip_transition)
