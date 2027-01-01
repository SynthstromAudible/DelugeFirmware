// peaks.cppm: a column's read and peak, its bar and its single-row brightness. Each Qn example pins the correct value
// on an input where main's renderer (`origin/main:src/deluge/gui/waveform/waveform_renderer.cpp`) went wrong.

#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.views.waveform.peaks;

using namespace deluge::ui::views::waveform;

namespace {

constexpr int32_t kI32Max = std::numeric_limits<int32_t>::max();
constexpr int32_t kI32Min = std::numeric_limits<int32_t>::min();

// A read stays small enough to return by value: its 16 columns of 12 bytes and its progress count.
static_assert(sizeof(PeakRead) <= 16 * 12 + sizeof(uint64_t));

const std::vector<int32_t> kValues{kI32Min / 2, -1, 0, 1, (1 << 23) - 1, 1 << 23, 1 << 24, kI32Max / 2};

} // namespace

// clang-format off
describe peaks_group("peaks.cppm", ${
	it("holds a peak only in a PEAK column", _ {
		const Peak p{.min = -5, .max = 9};
		expect(ColumnRead::of(p).peak().value()).to_equal(p);
		expect(ColumnRead::of(p).state()).to_equal(ColumnState::PEAK);
		expect(ColumnRead::pending().peak()).not_().to_have_value();
		expect(ColumnRead::pending().state()).to_equal(ColumnState::PENDING);
		expect(ColumnRead::past_end().peak()).not_().to_have_value();
		expect(ColumnRead::past_end().state()).to_equal(ColumnState::PAST_END);
		expect(ColumnRead{}).to_equal(ColumnRead::pending());
	});
	it("starts a read with every column pending, and counts the answered ones", _ {
		PeakRead read;
		expect(read.pending()).to_be_true();
		expect(read.answered()).to_equal(0);
		expect(PeakRead::all_past_end().pending()).to_be_false();
		expect(PeakRead::all_past_end().answered()).to_equal(16);
		read.set(3, ColumnRead::of({.min = 1, .max = 2}));
		read.set(4, ColumnRead::past_end());
		expect(read.answered()).to_equal(2);
		expect(read.column(3).state()).to_equal(ColumnState::PEAK);
		expect(read.column(4).state()).to_equal(ColumnState::PAST_END);
		expect(read.column(5).state()).to_equal(ColumnState::PENDING);
	});
	it("sees pending columns only inside the range it is asked about", _ {
		PeakRead read = PeakRead::all_past_end();
		read.set(10, ColumnRead::pending());
		expect(read.pending(0, 10)).to_be_false();
		expect(read.pending(10, 11)).to_be_true();
		expect(read.pending(11, 16)).to_be_false();
		expect(read.pending()).to_be_true();
	});
	it("gives a column's bar only where it holds a peak", _ {
		PeakRead read;
		const Peak p{.min = -(1 << 22), .max = 1 << 22};
		read.set(2, ColumnRead::of(p));
		read.set(3, ColumnRead::past_end());
		expect(read.bar(2, 0, 1 << 20).value()).to_equal(bar_of(p, 0, 1 << 20));
		expect(read.bar(3, 0, 1 << 20)).not_().to_have_value();
		expect(read.bar(4, 0, 1 << 20)).not_().to_have_value();
	});
	it("Q14: draws a full-scale column at full height, saturating instead of wrapping", _ {
		const Peak p{.min = 0, .max = kI32Max};
		const Bar b = bar_of(p, -1, (1 << 28) - 1);
		expect(b.top).to_be_between((8 << 24) - 1, (8 << 24) + 1);
		expect(b.bottom).to_be_between(-1, 1);
		// Main's 32-bit subtraction wrapped this top below the centre.
		const Peak far{.min = 0, .max = 1 << 29};
		expect(bar_of(far, 0, 1 << 20).top).to_equal(kI32Max);
	});
	it("Q15: draws the one-pad bar at the centre for a span of 0 or less", _ {
		const Bar centred{.bottom = -(1 << 23), .top = 1 << 23};
		for (const int32_t low : kValues) {
			for (const int32_t high : kValues) {
				if (low <= high) {
					expect(bar_of({.min = low, .max = high}, 0, 0)).to_equal(centred);
					expect(bar_of({.min = low, .max = high}, 7, -1)).to_equal(centred);
				}
			}
		}
		// At -1 main negated each end past the int32_t range, and the narrowing wrapped them to a bar 48 pads tall; at 0
		// it divided by zero.
	});
	it("Q16: measures the most negative value, clamps the ratio before narrowing, and draws a silent waveform dark", _ {
		expect(single_row_brightness({.min = kI32Min, .max = 0}, kI32Max)).to_equal(256);
		// Main's std::abs of the most negative value is undefined.
		expect(single_row_brightness({.min = 0, .max = 1 << 30}, 1)).to_equal(256);
		expect(single_row_brightness({.min = -3, .max = 3}, 0)).to_equal(0);
	});
	it("Q21 (kept): centres a too-thin bar on its own midpoint, one pad tall", _ {
		// 100..200 at 2^20 a pad scales to 1600..3200 (Q8.24): the bar is one pad about 2400.
		const Peak p{.min = 100, .max = 200};
		expect(bar_of(p, 0, 1 << 20)).to_equal(Bar{.bottom = 2400 - (1 << 23), .top = 2400 + (1 << 23)});
		// About centre 11 at 2^22 a pad: -2097196..2097096, so the midpoint is -50.
		const Peak q{.min = -(1 << 19), .max = (1 << 19) - 3};
		expect(bar_of(q, 11, 1 << 22)).to_equal(Bar{.bottom = -50 - (1 << 23), .top = -50 + (1 << 23)});
	});
});
// clang-format on

DELUGE_SPEC(peaks_spec, peaks_group)
