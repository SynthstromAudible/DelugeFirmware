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
#pragma once

#include "dsp/core/pack_f32.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <span>

/// @file
/// @brief fp::HalfbandDecimator: 2× to 1× through a 47-tap half-band FIR.
namespace deluge::dsp::fp {

/// @brief The half-band filter's side taps: tap k sits at ±(2k + 1) from the centre, whose tap is 0.5; the even
/// offsets are zero.
/// @details Equiripple by the half-length method: a 24-tap Parks–McClellan low-pass with passband [0, 0.4] whose taps,
/// halved, sit on the odd offsets, normalised to unity at DC. With f32 taps: stopband ≤ −75 dB from 0.3 of the input
/// rate, passband ripple ≤ 0.0016 dB to 0.2.
inline constexpr std::array<f32, 12> kHalfbandTaps{
    3.165122867e-01f, -1.006749123e-01f, 5.495452881e-02f, -3.398614749e-02f, 2.171720751e-02f, -1.379114948e-02f,
    8.501125500e-03f, -4.989150446e-03f, 2.729662694e-03f, -1.352346851e-03f, 5.768256960e-04f, -1.979254739e-04f};
/// @brief The filter's length in input samples.
inline constexpr std::size_t kHalfbandLength = (4 * kHalfbandTaps.size()) - 1;

/// @brief One output for every two inputs, low-passed at a quarter of the input rate.
/// @details **Windows in place.** Each output reads its kHalfbandLength inputs where they lie: in the block, or for a
/// block's first outputs, whose windows reach back into the block before, in a stitched copy of the previous block's
/// last inputs and this block's first. Nothing is written per input; the history is copied once per block.
/// **Three sums.** The taps split round-robin across three partial sums, added at the end, so no output waits on one
/// long multiply-add chain. The order is fixed, so each lane's result is the scalar's bit for bit, and a signal
/// decimated in blocks of any sizes gives the same output as in one block.
/// @tparam V f32, or Pack<f32, N> for one stream per lane.
template <class V>
class HalfbandDecimator {
public:
	/// @brief The filter's group delay, in input samples.
	static constexpr std::size_t kInputDelay = kHalfbandLength / 2;

	/// @brief Silence in the history.
	void reset() { history_.fill(V{0.f}); }

	/// @brief @p in decimated into @p out.
	/// @pre `in.size() == 2 * out.size()`.
	void decimate(std::span<const V> in, std::span<V> out) {
		assert(in.size() == 2 * out.size());
		// Output m's window is inputs 2m + 1 − kHistory … 2m + 1 of this block; it reaches before the block while
		// 2m + 1 < kHistory, and those windows read the stitched copy, offset by kHistory.
		const std::size_t head = std::min(in.size(), kHistory);
		std::copy(history_.begin(), history_.end(), stitched_.begin());
		std::copy_n(in.begin(), head, stitched_.begin() + kHistory);
		const std::size_t stitched_outputs = std::min(out.size(), kHistory / 2);
		for (std::size_t m = 0; m < stitched_outputs; ++m) {
			out[m] = window(stitched_.data() + (2 * m) + 1);
		}
		for (std::size_t m = stitched_outputs; m < out.size(); ++m) {
			out[m] = window(in.data() + (2 * m) + 1 - kHistory);
		}
		// The history is the last kHistory inputs: from the block, or for a short block, the stitched copy's tail.
		if (in.size() >= kHistory) {
			std::copy(in.end() - kHistory, in.end(), history_.begin());
		}
		else {
			std::copy_n(stitched_.begin() + in.size(), kHistory, history_.begin());
		}
	}

private:
	/// The inputs before a window's newest: its other kHalfbandLength − 1.
	static constexpr std::size_t kHistory = kHalfbandLength - 1;

	/// One output from the kHalfbandLength inputs at @p x, oldest first.
	[[nodiscard]] [[gnu::always_inline]] static V window(const V* x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_assert(kHalfbandTaps.size() % 3 == 0);
		V a = x[kInputDelay] * V{0.5f};
		V b{0.f};
		V c{0.f};
		for (std::size_t k = 0; k < kHalfbandTaps.size(); k += 3) {
			a = mul_add(a, x[kInputDelay - ((2 * k) + 1)] + x[kInputDelay + ((2 * k) + 1)], V{kHalfbandTaps[k]});
			b = mul_add(b, x[kInputDelay - ((2 * k) + 3)] + x[kInputDelay + ((2 * k) + 3)], V{kHalfbandTaps[k + 1]});
			c = mul_add(c, x[kInputDelay - ((2 * k) + 5)] + x[kInputDelay + ((2 * k) + 5)], V{kHalfbandTaps[k + 2]});
		}
		return (a + b) + c;
	}

	std::array<V, kHistory> history_{};
	std::array<V, 2 * kHistory> stitched_{};
};

} // namespace deluge::dsp::fp
