#include "support/grid_state.h"
#include "support/printers/color_printer.h"
#include <array>
#include <cstddef>
#include <cstdint>

#include "cppspec.hpp"
#include "support/golden.h"
#include "support/spec_main.h"

import deluge.ui.gfx.grid.tween;
import deluge.base.numeric.divide;

using deluge::ui::gfx::Color;

using namespace deluge::ui::gfx::grid;

namespace {

/// Three colours so a blend that mixes the wrong pair is visible in every channel, laid out with
/// black gaps so the "is this source pad lit" test the tweens use for occupancy gets exercised.
constexpr Color kRed{255, 0, 0};
constexpr Color kGreen{0, 255, 0};
constexpr Color kBlack{0, 0, 0};

constexpr Color kPalette[3] = {Color{200, 40, 40}, Color{40, 200, 60}, Color{50, 60, 220}};

PadGrid make_test_grid(uint32_t seed) {
	PadGrid g(kDelugeGrid);
	for (uint8_t y = 0; y < kDelugeGrid.rows; y++) {
		for (uint8_t x = 0; x < kDelugeGrid.cols(); x++) {
			const uint32_t h = x * 7u + y * 13u + seed * 3u;
			if (h % 5u == 0u) {
				continue; // black
			}
			g.set(x, y, kPalette[h % 3u]);
		}
	}
	return g;
}

} // namespace

// clang-format off
describe tween("gfx::grid tweens", $ {
	it("fade hits both endpoints exactly", _ {
		PadGrid a(kDelugeGrid), b(kDelugeGrid), out(kDelugeGrid);
		a.set(2, 2, Color{200, 0, 0});
		b.set(2, 2, Color{0, 0, 200});
		fade(a, b, 0, out);
		expect(out.at(2, 2)).to_equal(Color{200, 0, 0});
		fade(a, b, 65535, out);
		expect(out.at(2, 2)).to_equal(Color{0, 0, 200});
		expect(out.dirty_rows()).to_equal(0xFFu);
	});

	it("scroll_horizontal moves main pads and pulls incoming columns in, leaving the sidebar alone", _ {
		PadGrid a(kDelugeGrid), in(kDelugeGrid), out(kDelugeGrid);
		a.set(0, 0, Color{9, 9, 9});
		a.set(16, 0, Color{7, 7, 7});      // sidebar
		in.set(15, 0, Color{1, 2, 3});     // rightmost incoming main column
		scroll_horizontal(a, in, 1, out); // content moves right by one
		expect(out.at(1, 0)).to_equal(Color{9, 9, 9});
		expect(out.at(0, 0)).to_equal(Color{1, 2, 3});
		expect(out.at(16, 0)).to_equal(Color{7, 7, 7});
		in.set(0, 0, Color{4, 4, 4});
		scroll_horizontal(a, in, -1, out); // content moves left by one; column 15 comes from incoming's column 0
		expect(out.at(15, 0)).to_equal(Color{4, 4, 4});
		expect(out.at(0, 0)).to_equal(Color{0, 0, 0});
	});

	it("scroll_vertical moves rows", _ {
		PadGrid a(kDelugeGrid), in(kDelugeGrid), out(kDelugeGrid);
		a.set(3, 0, Color{5, 5, 5});
		in.set(3, 7, Color{6, 6, 6});
		scroll_vertical(a, in, 1, out);
		expect(out.at(3, 1)).to_equal(Color{5, 5, 5});
		expect(out.at(3, 0)).to_equal(Color{6, 6, 6});
	});

	it("clamps scroll_horizontal's offset to the main-axis extent", _ {
		PadGrid a(kDelugeGrid), in(kDelugeGrid), out16(kDelugeGrid), out17(kDelugeGrid);
		a.set(0, 0, Color{9, 9, 9});
		a.set(16, 0, Color{7, 7, 7}); // sidebar
		in.set(5, 3, Color{1, 2, 3});
		// offset = 17 has no more meaning than offset = 16 (the full main-axis extent): both must
		// clamp to the same all-incoming-on-main-columns result, without reading out of range.
		scroll_horizontal(a, in, 16, out16);
		scroll_horizontal(a, in, 17, out17);
		expect(grid_to_state(out17)).to_equal(grid_to_state(out16));
		for (uint8_t x = 0; x < kDelugeGrid.main_cols; x++) {
			expect(out17.at(x, 3)).to_equal(in.at(x, 3));
		}
		expect(out17.at(16, 0)).to_equal(Color{7, 7, 7}); // sidebar still comes from `a`, untouched
	});

	it("clamps scroll_vertical's offset to the row extent", _ {
		PadGrid a(kDelugeGrid), in(kDelugeGrid), out8(kDelugeGrid), out9(kDelugeGrid);
		a.set(1, 0, Color{9, 9, 9});
		in.set(4, 2, Color{8, 8, 8});
		// offset = -9 has no more meaning than offset = -8 (the full row extent): both must clamp
		// to the same all-incoming result (sidebar columns included), without reading out of range.
		scroll_vertical(a, in, -8, out8);
		scroll_vertical(a, in, -9, out9);
		expect(grid_to_state(out9)).to_equal(grid_to_state(out8));
		for (uint8_t x = 0; x < kDelugeGrid.cols(); x++) {
			expect(out9.at(x, 0)).to_equal(in.at(x, 0));
		}
	});

	it("grey_out dims main pads only", _ {
		PadGrid a(kDelugeGrid), out(kDelugeGrid);
		a.set(0, 0, Color{255, 255, 255});
		a.set(17, 0, Color{255, 255, 255});
		// Color::grey_out's proportion is on a ~0..6500000 scale (see pad_leds.cpp/session_view.cpp/
		// song_preview.cpp callers), not the 0..65535 scale Color::blend's index uses -- 65536/2 leaves
		// a white pixel completely unchanged under the real formula, so use a value on the real scale.
		grey_out(a, 6500000 / 2, out);
		expect(out.at(0, 0).r).to_be_less_than(uint8_t(255));
		expect(out.at(17, 0)).to_equal(Color{255, 255, 255});
	});

	// --- smear scroll -------------------------------------------------------------------------
	// No legacy software equivalent to compare against (horizontal::renderScroll hands the
	// intermediate positions to the PIC), so: one hand-computed half-pad blend, and the property
	// that ties the port back to the legacy behaviour that *does* exist -- a whole-pad offset must
	// reproduce the whole-square scroll exactly.

	it("smear_scroll_horizontal splits a pad evenly across two columns at a half-pad offset", _ {
		PadGrid a(kDelugeGrid), in(kDelugeGrid), out(kDelugeGrid);
		a.set(5, 0, Color{200, 100, 50});
		smear_scroll_horizontal(a, in, 32768, out); // half a pad to the right
		// col 5 samples [4, 5] at frac 0.5 -> half of {200,100,50}; col 6 samples [5, 6] -> the
		// other half. Color::blend_channel2 rounds: (200*32768 + 32768) >> 16 == 100, 100 -> 50,
		// 50 -> 25.
		expect(out.at(5, 0)).to_equal(Color{100, 50, 25});
		expect(out.at(6, 0)).to_equal(Color{100, 50, 25});
		expect(out.at(4, 0)).to_equal(Color{0, 0, 0});
		expect(out.at(7, 0)).to_equal(Color{0, 0, 0});
		expect(out.dirty_rows()).to_equal(0xFFu);
	});

	it("smear_scroll_vertical splits a pad evenly across two rows at a half-pad offset", _ {
		PadGrid a(kDelugeGrid), in(kDelugeGrid), out(kDelugeGrid);
		a.set(3, 2, Color{200, 100, 50});
		smear_scroll_vertical(a, in, 32768, out); // half a pad down
		expect(out.at(3, 2)).to_equal(Color{100, 50, 25});
		expect(out.at(3, 3)).to_equal(Color{100, 50, 25});
		expect(out.at(3, 1)).to_equal(Color{0, 0, 0});
	});

	it("smear scroll at a whole-pad offset is exactly the whole-square scroll", _ {
		PadGrid a = make_test_grid(11), in = make_test_grid(12);
		for (int32_t pads = -3; pads <= 3; pads++) {
			PadGrid smeared(kDelugeGrid), stepped(kDelugeGrid);
			smear_scroll_horizontal(a, in, pads * 65536, smeared);
			scroll_horizontal(a, in, pads, stepped);
			expect(grid_to_state(smeared)).to_equal(grid_to_state(stepped));
			smear_scroll_vertical(a, in, pads * 65536, smeared);
			scroll_vertical(a, in, pads, stepped);
			expect(grid_to_state(smeared)).to_equal(grid_to_state(stepped));
		}
	});

	it("smear scroll clamps to the full extent, reading black past the wrapped edge", _ {
		PadGrid a = make_test_grid(13), in = make_test_grid(14);
		PadGrid at_extent(kDelugeGrid), past_extent(kDelugeGrid);
		smear_scroll_horizontal(a, in, 16 * 65536, at_extent);
		smear_scroll_horizontal(a, in, 40 * 65536, past_extent);
		expect(grid_to_state(past_extent)).to_equal(grid_to_state(at_extent));
		smear_scroll_vertical(a, in, -8 * 65536, at_extent);
		smear_scroll_vertical(a, in, -40 * 65536, past_extent);
		expect(grid_to_state(past_extent)).to_equal(grid_to_state(at_extent));
	});

	// --- zoom ---------------------------------------------------------------------------------

	it("zoom starts on `from` at native scale", _ {
		PadGrid from = make_test_grid(3), to = make_test_grid(4), out(kDelugeGrid);
		zoom(from, to, ZoomParams{6, 3, 9 * 65536, 9 * 65536, 0}, out);
		for (uint8_t y = 0; y < kDelugeGrid.rows; y++) {
			for (uint8_t x = 0; x < kDelugeGrid.cols(); x++) {
				expect(out.at(x, y)).to_equal(from.at(x, y));
			}
		}
	});

	it("expand_collapse starts fully expanded on `from`, over `to` where `from` is dark", _ {
		PadGrid from = make_test_grid(3), to = make_test_grid(4), out(kDelugeGrid);
		expand_collapse(from, to, ExpandCollapseParams{0, 5, true, 0}, out);
		for (uint8_t y = 0; y < kDelugeGrid.rows; y++) {
			for (uint8_t x = 0; x < kDelugeGrid.cols(); x++) {
				const Color f = from.at(x, y);
				expect(out.at(x, y)).to_equal((f.r | f.g | f.b) ? f : to.at(x, y));
			}
		}
	});

	it("explode is fully imploded at t = 0 and spreads as it runs", _ {
		PadGrid from = make_test_grid(3), out(kDelugeGrid);
		auto lit_count = [&out] {
			int32_t n = 0;
			for (uint8_t y = 0; y < kDelugeGrid.rows; y++) {
				for (uint8_t x = 0; x < kDelugeGrid.cols(); x++) {
					const Color c = out.at(x, y);
					n += ((c.r | c.g | c.b) != 0) ? 1 : 0;
				}
			}
			return n;
		};
		explode(from, ExplodeParams{3 * 65536, 4 * 65536, 5 * 65536, false, 0}, out);
		const int32_t at_rest = lit_count();
		explode(from, ExplodeParams{3 * 65536, 4 * 65536, 5 * 65536, false, 32768}, out);
		const int32_t half_way = lit_count();
		explode(from, ExplodeParams{3 * 65536, 4 * 65536, 5 * 65536, false, 65535}, out);
		const int32_t spread = lit_count();
		expect(at_rest).to_be_less_than(half_way);
		expect(half_way).to_be_less_than(spread);
	});

	// A waveform zooms between levels that need not be powers of two (3000 to 2048 shares a bit width), and legacy
	// takes the step from the encoder instead (`WaveformBasicNavigator::zoom`'s `zoomMagnitude`).
	it("zoom takes a given step over the levels' bit widths, the levels then naming only the direction", _ {
		PadGrid from = make_test_grid(3), to = make_test_grid(4);
		PadGrid given(kDelugeGrid), powers(kDelugeGrid), wider(kDelugeGrid);
		zoom(from, to, ZoomParams{3000, 2048, 9 * 65536, 9 * 65536, 32768, 1}, given);
		zoom(from, to, ZoomParams{2, 1, 9 * 65536, 9 * 65536, 32768}, powers);
		zoom(from, to, ZoomParams{3000, 2048, 9 * 65536, 9 * 65536, 32768, 2}, wider);
		expect(grid_to_state(given)).to_equal(grid_to_state(powers));
		expect(grid_to_state(wider)).not_().to_equal(grid_to_state(given));
	});

	// Main's two `#define`s alias the pin squares to one array, so they always agree; the tween addresses them apart.
	it("zoom's two pin squares are independent, and agreeing is main's case", _ {
		PadGrid from = make_test_grid(3), to = make_test_grid(4);
		PadGrid aliased(kDelugeGrid), split(kDelugeGrid), also_aliased(kDelugeGrid);
		zoom(from, to, ZoomParams{6, 3, 9 * 65536, 9 * 65536, 32768}, aliased);
		zoom(from, to, ZoomParams{6, 3, 9 * 65536, 5 * 65536, 32768}, split);
		zoom(from, to, ZoomParams{6, 3, 9 * 65536, 9 * 65536, 32768}, also_aliased);
		// Pinning the incoming image at a different square really does move it...
		expect(grid_to_state(split)).not_().to_equal(grid_to_state(aliased));
		// ...and the aliased call is deterministic, i.e. the difference is the pin, not noise.
		expect(grid_to_state(also_aliased)).to_equal(grid_to_state(aliased));
	});

	// --- goldens ------------------------------------------------------------------------------
	// Recorded while the tweens matched main's byte for byte, so each frame pins main's output.

	it("freezes a mid-transition frame of each new tween", _ {
		PadGrid a = make_test_grid(1), b = make_test_grid(7), out(kDelugeGrid);

		smear_scroll_horizontal(a, b, 3 * 65536 + 32768, out);
		expect_golden(self, "gfx/grid/tween_smear_scroll_horizontal.state", grid_to_state(out));
		smear_scroll_vertical(a, b, 2 * 65536 + 16384, out);
		expect_golden(self, "gfx/grid/tween_smear_scroll_vertical.state", grid_to_state(out));

		zoom(a, b, ZoomParams{6, 3, 9 * 65536, 9 * 65536, 32768}, out);
		expect_golden(self, "gfx/grid/tween_zoom_in.state", grid_to_state(out));
		zoom(a, b, ZoomParams{3, 6, 9 * 65536, 9 * 65536, 32768}, out);
		expect_golden(self, "gfx/grid/tween_zoom_out.state", grid_to_state(out));

		explode(a, ExplodeParams{3 * 65536, 4 * 65536, 5 * 65536, false, 32768}, out);
		expect_golden(self, "gfx/grid/tween_explode.state", grid_to_state(out));
		// A different `t` from the explode above: at t == 32768 the implode branch computes the
		// same explodedness, so the two frames would be identical.
		explode(a, ExplodeParams{3 * 65536, 4 * 65536, 5 * 65536, true, 16384}, out);
		expect_golden(self, "gfx/grid/tween_implode.state", grid_to_state(out));

		expand_collapse(a, b, ExpandCollapseParams{0, 5, true, 32768}, out);
		expect_golden(self, "gfx/grid/tween_collapse.state", grid_to_state(out));
		// Likewise: `collapsing` only flips `t`, so a mid-point `t` renders the same frame either
		// way -- take the expand golden a quarter of the way through instead.
		expand_collapse(a, b, ExpandCollapseParams{0, 5, false, 16384}, out);
		expect_golden(self, "gfx/grid/tween_expand.state", grid_to_state(out));
	});
});

// draw_square composites one animated source square onto a destination pad. Every pad animation - clip collapse and
// expand, explode, fade, zoom, scroll - composites through it, so these pin the accumulation contract it relies on.
describe draw_square_group("gfx::grid::draw_square", ${
	it("drawing onto an empty square gives the colour", _ {
		uint8_t occupancy = 0;
		expect(draw_square(kRed, 65535, kBlack, &occupancy)).to_equal(kRed);
		expect(occupancy).to_equal(uint8_t{64});
	});

	it("drawing at zero intensity leaves the square alone", _ {
		// A source row landing exactly on a pad boundary contributes zero intensity to the neighbouring pad. That must
		// leave the pad as it was, not wipe it to black.
		uint8_t occupancy = 64;
		expect(draw_square(kGreen, 0, kRed, &occupancy)).to_equal(kRed);
	});

	it("overlapping contributions accumulate", _ {
		// Two half-intensity sources landing on one pad must both show up. Discarding what is already there leaves only
		// the last writer (pure green), and animations drop colour mid-flight.
		uint8_t occupancy = 0;
		Color square = draw_square(kRed, 32768, kBlack, &occupancy);
		square = draw_square(kGreen, 32768, square, &occupancy);
		expect(square).to_equal(Color{128, 128, 0});
		expect(occupancy).to_equal(uint8_t{64});
	});

	it("occupancy saturates rather than wrapping", _ {
		uint8_t occupancy = 0;
		Color square = kBlack;
		for (int32_t i = 0; i < 8; i++) {
			square = draw_square(kRed, 65535, square, &occupancy);
		}
		expect(occupancy).to_equal(uint8_t{64});
		expect(square).to_equal(kRed);
	});

	it("shrinks the old colour by the quotient an integer divide gives, for every occupancy", _ {
		// The share of the old colour kept, (max_old << 16) / occupancy, for each max_old a 16-bit intensity leaves
		// (0 to 64) and each occupancy byte that exceeds it
		for (int32_t max_old = 0; max_old <= 64; ++max_old) {
			for (int32_t occupancy = max_old + 1; occupancy <= 255; ++occupancy) {
				expect(deluge::base::numeric::divide_by_small(max_old << 16, occupancy)).to_equal((max_old << 16) / occupancy);
			}
		}
	});
});

DELUGE_SPEC(tween_spec, tween, draw_square_group)
