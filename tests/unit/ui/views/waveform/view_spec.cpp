// view.cppm's opens, clamps, scrolls and zooms on the inputs where main's navigator
// (`origin/main:src/deluge/gui/waveform/waveform_basic_navigator.cpp`) went wrong, each Qn example pinning the correct
// value.

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.views.waveform.peaks;
import deluge.ui.views.waveform.view;

using namespace deluge::ui::views::waveform;

namespace {

constexpr int64_t kI32Max = std::numeric_limits<int32_t>::max();

/// @brief The pins of a zone at @p v, by column, in zone order (start, loop start, loop end, end): none for an unset
///        one. The loop end and end pin by their column's right edge.
std::array<MarkerPin, 4> pins_at(const WaveformView& v, std::array<std::optional<int64_t>, 4> columns) {
	constexpr std::array<bool, 4> kRightEdge{false, false, true, true};
	std::array<MarkerPin, 4> pins{};
	for (size_t m = 0; m < 4; m++) {
		const std::optional<int64_t> column = columns[m];
		pins[m] = {.position = column ? v.scroll() + (*column * v.zoom()) + (kRightEdge[m] ? v.zoom() : 0) : 0,
		           .column = column,
		           .right_edge = kRightEdge[m]};
	}
	return pins;
}

} // namespace

// clang-format off
describe view_group("view.cppm", ${
	it("Q4: gives an empty waveform a whole zoom of 1, and neither zoom direction moves it", _ {
		const WaveformView empty = WaveformView::open(0, std::nullopt);
		expect(empty.max_zoom()).to_equal(1);
		expect(empty.scroll()).to_equal(0);
		expect(empty.zoom()).to_equal(1);
		expect(empty.zoomed(1, {}, std::nullopt, false)).not_().to_have_value();
		expect(empty.zoomed(-1, {}, std::nullopt, false)).not_().to_have_value();
		expect(WaveformView::open((uint64_t{1} << 36) + 1, std::nullopt).max_zoom()).to_equal((int64_t{1} << 32) + 1);
	});
	it("Q5: steps the zoom in 64 bits past 2^30", _ {
		const uint64_t long_file = uint64_t{1} << 40;
		const auto in = [&](int64_t zoom) {
			return WaveformView::open(long_file, Window{.scroll = 0, .zoom = zoom}).zoomed(1, {}, std::nullopt, false);
		};
		expect(in((int64_t{1} << 31) + 1).value().zoom()).to_equal(int64_t{1} << 30);
		expect(in((int64_t{1} << 31) - 1).value().zoom()).to_equal(int64_t{1} << 30);
		const auto out = WaveformView::open(long_file, Window{.scroll = 0, .zoom = int64_t{1} << 32})
		                     .zoomed(-1, {}, std::nullopt, false);
		expect(out.value().zoom()).to_equal(int64_t{1} << 33);
		// Main narrowed its zoom limit to 32 bits, so 2^36 became 0 and it refused to zoom out; zooming in, its
		// power-of-two search stopped below 2^31 and read an uninitialised value.
	});
	it("Q6: keeps a centre-pinned frame past 2^31 where it was", _ {
		const int64_t zoom = int64_t{1} << 20;
		const WaveformView v = WaveformView::open(uint64_t{1} << 33, Window{.scroll = int64_t{1} << 31, .zoom = zoom});
		const WaveformView r = v.zoomed(1, {}, std::nullopt, false).value();
		const int64_t pinned = (int64_t{1} << 31) + 8 * zoom;
		expect(r.scroll() + 8 * r.zoom()).to_equal(pinned);
	});
	it("Q7: measures every competing pin by its pin point", _ {
		const WaveformView v = WaveformView::open(1 << 20, Window{.scroll = 1 << 12, .zoom = 256});
		// The preferred pin (the end) off screen; the start at column 9, the loop end at column 7 (pin point 8).
		const std::array<MarkerPin, 4> pins = pins_at(v, {9, std::nullopt, 7, 20});
		const WaveformView r = v.zoomed(1, pins, 3, false).value();
		expect(r.scroll() + 8 * r.zoom()).to_equal(pins[2].position);
	});
	it("Q8: rounds a right-edge pin's scroll up with a true ceiling, never past the start", _ {
		// The end at column 0 (pin point 1), zoom 8 out to 16: the unaligned scroll is 8 - 16 = -8.
		const WaveformView v = WaveformView::open(1 << 20, Window{.scroll = 0, .zoom = 8});
		const std::array<MarkerPin, 4> pins = pins_at(v, {std::nullopt, std::nullopt, std::nullopt, 0});
		expect(v.zoomed(-1, pins, 3, false).value().scroll()).to_equal(0);
		// Unaligned at -2 at zoom 4: the end at column 0 of a zoom-2 view, zoomed out to 4.
		const WaveformView w = WaveformView::open(1 << 20, Window{.scroll = 0, .zoom = 2});
		const std::array<MarkerPin, 4> wp = pins_at(w, {std::nullopt, std::nullopt, std::nullopt, 0});
		expect(w.zoomed(-1, wp, 3, false).value().scroll()).to_equal(0);
		// Unaligned at exactly 0 at zoom 8: the end at column 1 of a zoom-4 view at scroll 8 (frame 16, pin point 2),
		// zoomed out to 8. Main's (0 - 1) / 8 truncated to 0 and rounded up a whole column.
		const WaveformView z = WaveformView::open(1 << 20, Window{.scroll = 8, .zoom = 4});
		const std::array<MarkerPin, 4> zp = pins_at(z, {std::nullopt, std::nullopt, std::nullopt, 1});
		expect(zp[3].position).to_equal(16);
		const WaveformView zr = z.zoomed(-1, zp, 3, false).value();
		expect(zr.zoom()).to_equal(8);
		expect(zr.scroll()).to_equal(0);
	});
	it("Q9: clamps past 2^32 frames in 64 bits", _ {
		const uint64_t length = (uint64_t{1} << 32) + 16;
		const WaveformView v = WaveformView::open(length, Window{.scroll = int64_t{1} << 32, .zoom = 1});
		expect(v.clamped(false).scroll()).to_equal(int64_t{1} << 32);
	});
	it("Q10: starts a waveform narrower than the view at column 0", _ {
		const WaveformView v = WaveformView::open(17, Window{.scroll = 0, .zoom = 2});
		expect(v.scroll()).to_equal(0);
		expect(v.zoom()).to_equal(2);
		expect(v.clamped(false).scroll()).to_equal(0);
	});
	it("Q11: scrolls past 2^31 with extra scroll right, refusing only at the end of 64 bits", _ {
		const uint64_t length = uint64_t{1} << 33;
		for (const int64_t scroll : {kI32Max + 1 - 16, kI32Max + 1}) {
			const WaveformView v = WaveformView::open(length, Window{.scroll = scroll, .zoom = 1});
			expect(v.scrolled(1, true, std::nullopt).value().scroll()).to_equal(scroll + 1);
		}
		const WaveformView big = WaveformView::open(uint64_t{1} << 36, Window{.scroll = int64_t{1} << 30,
		                                                                      .zoom = int64_t{1} << 28});
		expect(big.scrolled(1, true, std::nullopt)).to_have_value();
		// At zoom 2^58 the view moves right until its end, one past its last frame, would not fit in an int64_t:
		// fifteen columns on, at 15 * 2^58, the next view's end would be 2^63.
		const int64_t huge = int64_t{1} << 58;
		std::optional<WaveformView> edge = WaveformView::open(uint64_t{1} << 62, Window{.scroll = 0, .zoom = huge});
		int32_t moves = 0;
		for (std::optional<WaveformView> next = edge->scrolled(1, true, std::nullopt); next && moves < 64;
		     next = edge->scrolled(1, true, std::nullopt)) {
			edge = next;
			moves++;
		}
		expect(moves).to_equal(15);
		expect(edge->scroll()).to_equal(15 * huge);
	});
	it("Q11: moves across 2^31 at zoom 2^28 to its own frame", _ {
		// Main's refusal test passed (the wrapped sum is the scroll itself), but it kept the moved scroll in an
		// int32_t, so it landed at a wrapped negative frame.
		const int64_t zoom = int64_t{1} << 28;
		const WaveformView v = WaveformView::open(uint64_t{1} << 36, Window{.scroll = 7 * zoom, .zoom = zoom});
		expect(v.scroll()).to_equal(7 * zoom);
		expect(v.scrolled(1, true, std::nullopt).value().scroll()).to_equal(int64_t{1} << 31);
	});
	it("Q12: stops a left scroll at the waveform's start", _ {
		const WaveformView v = WaveformView::open(1 << 20, Window{.scroll = 3, .zoom = 8});
		expect(v.scrolled(-1, false, std::nullopt).value().scroll()).to_equal(0);
	});
	it("Q13: clamps a remembered zoom into the waveform's zooms", _ {
		const WaveformView v = WaveformView::open(100, Window{.scroll = 0, .zoom = 1000});
		expect(v.zoom()).to_equal(v.max_zoom());
		expect(v.max_zoom()).to_equal(7);
		expect(v.scroll()).to_equal(0);
		expect(v.zoomed_in()).to_be_false();
		expect(WaveformView::open(100, Window{.scroll = 0, .zoom = -5}).zoom()).to_equal(1);
	});
	it("Q18 (kept): an on-screen preferred pin wins over a nearer one before it", _ {
		const WaveformView v = WaveformView::open(1 << 20, Window{.scroll = 1 << 12, .zoom = 256});
		const std::array<MarkerPin, 4> pins = pins_at(v, {8, 2, std::nullopt, std::nullopt});
		const WaveformView r = v.zoomed(1, pins, 1, false).value();
		expect(r.zoom()).to_equal(128);
		expect(r.scroll() + 2 * r.zoom()).to_equal(pins[1].position);
	});
	it("Q19 (kept): refuses a right scroll at the end with no end marker to reach", _ {
		const WaveformView v = WaveformView::open(1 << 10, std::nullopt);
		expect(v.scrolled(1, false, std::nullopt)).not_().to_have_value();
	});
	it("Q20 (kept): steps zoom 5 in to 2 and 6 in to 4", _ {
		const auto in = [](int64_t zoom) {
			return WaveformView::open(1 << 20, Window{.scroll = 0, .zoom = zoom}).zoomed(1, {}, std::nullopt, false);
		};
		expect(in(5).value().zoom()).to_equal(2);
		expect(in(6).value().zoom()).to_equal(4);
	});
});
// clang-format on

DELUGE_SPEC(view_spec, view_group)
