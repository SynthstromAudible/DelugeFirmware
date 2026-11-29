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
/// @tparam V f32, or Pack<f32, N> for one stream per lane.
template <class V>
class HalfbandDecimator {
public:
	/// @brief The filter's group delay, in input samples.
	static constexpr std::size_t kInputDelay = kHalfbandLength / 2;

	/// @brief Silence in the history.
	void reset() {
		history_.fill(V{0.f});
		pos_ = 0;
	}

	/// @brief Takes the next two inputs, @p earlier first, and returns one output.
	[[nodiscard]] V step(V earlier, V later) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		push(earlier);
		push(later);
		const V* x = history_.data() + pos_; // the last kHalfbandLength inputs, oldest first
		V acc = x[kInputDelay] * V{0.5f};
		for (std::size_t k = 0; k < kHalfbandTaps.size(); ++k) {
			const std::size_t offset = (2 * k) + 1;
			acc = mul_add(acc, x[kInputDelay - offset] + x[kInputDelay + offset], V{kHalfbandTaps[k]});
		}
		return acc;
	}

	/// @brief @p in decimated into @p out.
	/// @pre `in.size() == 2 * out.size()`.
	void decimate(std::span<const V> in, std::span<V> out) {
		assert(in.size() == 2 * out.size());
		for (std::size_t i = 0; i < out.size(); ++i) {
			out[i] = step(in[2 * i], in[(2 * i) + 1]);
		}
	}

private:
	/// Writes @p x twice, kHalfbandLength apart, so the last kHalfbandLength inputs always sit contiguous.
	void push(V x) {
		history_[pos_] = x;
		history_[pos_ + kHalfbandLength] = x;
		pos_ = (pos_ + 1 == kHalfbandLength) ? 0 : pos_ + 1;
	}

	std::array<V, 2 * kHalfbandLength> history_{};
	std::size_t pos_ = 0;
};

} // namespace deluge::dsp::fp
