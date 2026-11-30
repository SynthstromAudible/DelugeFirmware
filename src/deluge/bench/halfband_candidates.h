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
#include <cstddef>
#include <span>

/// @file
/// @brief A shorter half-band FIR for the float_warp list to time against fp::HalfbandDecimator: the same windows read
/// in place over three sums, with fewer taps.
namespace deluge::bench {

/// @brief The 35-tap half-band's side taps: tap k at ±(2k + 1) from the centre's 0.5.
/// @details kHalfbandTaps' method at 9 taps instead of 12 (a 18-tap Parks–McClellan low-pass with passband [0, 0.4],
/// halved, normalised to unity at DC): with f32 taps, stopband ≤ −57.4 dB from 0.3 of the input rate, passband within
/// 0.012 dB to 0.2.
inline constexpr std::array<dsp::f32, 9> kHalfband35Taps{3.155008852e-01f,  -9.899665415e-02f, 5.253249034e-02f,
                                                         -3.105170466e-02f, 1.856645569e-02f,  -1.072153356e-02f,
                                                         5.759831518e-03f,  -2.744152211e-03f, 1.154396799e-03f};

/// @brief 2× to 1× through the 35-tap half-band, as fp::HalfbandDecimator does through its 47.
template <class V>
class Halfband35Decimator {
public:
	static constexpr std::size_t kLength = (4 * kHalfband35Taps.size()) - 1; ///< Inputs per window.
	static constexpr std::size_t kHistory = kLength - 1;                     ///< Inputs carried between blocks.

	void reset() { history_ = {}; }
	/// @pre `in.size() == 2 * out.size()`.
	void decimate(std::span<const V> in, std::span<V> out) {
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
		if (in.size() >= kHistory) {
			std::copy(in.end() - kHistory, in.end(), history_.begin());
		}
		else {
			std::copy_n(stitched_.begin() + in.size(), kHistory, history_.begin());
		}
	}

private:
	[[nodiscard]] [[gnu::always_inline]] static V window(const V* x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_assert(kHalfband35Taps.size() % 3 == 0);
		using dsp::mul_add;
		constexpr std::size_t kCentre = kLength / 2;
		V a = x[kCentre] * V{0.5f};
		V b{0.f};
		V c{0.f};
		for (std::size_t k = 0; k < kHalfband35Taps.size(); k += 3) {
			a = mul_add(a, x[kCentre - ((2 * k) + 1)] + x[kCentre + ((2 * k) + 1)], V{kHalfband35Taps[k]});
			b = mul_add(b, x[kCentre - ((2 * k) + 3)] + x[kCentre + ((2 * k) + 3)], V{kHalfband35Taps[k + 1]});
			c = mul_add(c, x[kCentre - ((2 * k) + 5)] + x[kCentre + ((2 * k) + 5)], V{kHalfband35Taps[k + 2]});
		}
		return (a + b) + c;
	}

	std::array<V, kHistory> history_{};
	std::array<V, 2 * kHistory> stitched_{};
};

} // namespace deluge::bench
