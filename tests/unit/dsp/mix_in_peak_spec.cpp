/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

// mix_in_peak: the send's return, rendered on its own, added into the mix with the wrapping add the reverbs use, and
// the largest magnitude it held. Pinned on hand-computed frames, the extremes (INT32_MIN's magnitude is 2^31), an odd
// length, and against adding in place frame by frame over full-scale noise.

#include "dsp/core/fixed_point.h"
#include "dsp/fixed/mix/mix_in_peak.h"

#include "dsp/core/stereo_sample.h"
#include "dsp/core/types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using deluge::dsp::Q;
using deluge::dsp::StereoSample;
using deluge::dsp::fixed::mix_in_peak;

namespace {
StereoSample frame(int32_t l, int32_t r) {
	return {.l = Q<31>::from_raw(l), .r = Q<31>::from_raw(r)};
}
} // namespace

// clang-format off
describe mix_in_peak_spec_body("mix_in_peak", ${
	it("adds each frame into the mix and returns the largest magnitude added", _ {
		const std::array<StereoSample, 3> wet{frame(100, -300), frame(-7, 250), frame(0, 1)};
		std::array<StereoSample, 3> mix{frame(1, 2), frame(3, 4), frame(5, 6)};
		expect(mix_in_peak(wet, mix).raw()).to_equal(300);
		expect(mix[0].l.raw()).to_equal(101);
		expect(mix[0].r.raw()).to_equal(-298);
		expect(mix[1].l.raw()).to_equal(-4);
		expect(mix[2].r.raw()).to_equal(7);
	});

	it("wraps as the reverbs' adds do, and saturates INT32_MIN's magnitude to INT32_MAX", _ {
		constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
		constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
		const std::array<StereoSample, 1> wet{frame(kMin, 1)};
		std::array<StereoSample, 1> mix{frame(-1, kMax)};
		expect(mix_in_peak(wet, mix).raw()).to_equal(kMax);
		expect(mix[0].l.raw()).to_equal(kMax);
		expect(mix[0].r.raw()).to_equal(kMin);
	});

	it("returns 0 for silence and for no frames", _ {
		std::array<StereoSample, 5> mix{frame(9, 9), frame(9, 9), frame(9, 9), frame(9, 9), frame(9, 9)};
		const std::array<StereoSample, 5> silent{};
		expect(mix_in_peak(silent, mix).raw()).to_equal(0);
		expect(mix[4].l.raw()).to_equal(9);
		expect(mix_in_peak(std::span<const StereoSample>{}, std::span<StereoSample>{}).raw()).to_equal(0);
	});

	it("matches a frame-by-frame add over full-scale noise, at every length up to 37", _ {
		uint32_t seed = 0x1234567U;
		auto next = [&] {
			seed = (seed * 1664525U) + 1013904223U;
			return static_cast<int32_t>(seed);
		};
		int32_t bad = 0;
		for (std::size_t n = 0; n <= 37; ++n) {
			std::vector<StereoSample> wet(n);
			std::vector<StereoSample> mix(n);
			for (std::size_t i = 0; i < n; ++i) {
				wet[i] = frame(next(), next());
				mix[i] = frame(next(), next());
			}
			std::vector<StereoSample> want = mix;
			int32_t want_peak = 0;
			for (std::size_t i = 0; i < n; ++i) {
				for (const auto [w, m] : {std::pair{wet[i].l.raw(), &want[i].l}, std::pair{wet[i].r.raw(), &want[i].r}}) {
					*m = Q<31>::from_raw(static_cast<int32_t>(static_cast<uint32_t>(m->raw()) + static_cast<uint32_t>(w)));
					const int32_t magnitude = w == std::numeric_limits<int32_t>::min() ? std::numeric_limits<int32_t>::max()
					                          : w < 0                                  ? -w
					                                                                   : w;
					want_peak = magnitude > want_peak ? magnitude : want_peak;
				}
			}
			bad += mix_in_peak(wet, mix).raw() == want_peak ? 0 : 1;
			for (std::size_t i = 0; i < n; ++i) {
				bad += mix[i].l == want[i].l && mix[i].r == want[i].r ? 0 : 1;
			}
		}
		expect(bad).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(mix_in_peak_spec, mix_in_peak_spec_body)
