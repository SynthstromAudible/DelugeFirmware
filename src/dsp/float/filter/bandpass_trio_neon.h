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

#include "dsp/core/fast_math.h"
#include "dsp/core/neon_estimates.h"
#include "dsp/float/filter/bandpass_trio.h"

#include <argon.hpp>
#include <cstddef>
#include <numbers>

/// @file
/// @brief main's lanes policy for fp::BandpassTrioT, over Argon, since next's dsp::Pack (the policy next uses,
/// bandpass_trio_pack.h) does not build under GCC. Main's own; next does not have it.
/// @details 2^x is main's dsp::fast_exp2 and the reciprocal main's neon::reciprocal (the A9's estimate and steps, on
/// the device and in the specs alike); tan(π·fc) follows next's detail::fast_tan_pi. They match next's float library
/// in method and accuracy, not bit for bit: main builds with -ffast-math, and nothing on main compares against it.
/// When main moves to next's slot chain, this file goes and the kernel stays.
namespace deluge::dsp::fp {

struct TrioNeonLanes {
	using V4 = Argon<float>;
	using V2 = ArgonHalf<float>;

	[[gnu::always_inline]] static V4 splat4(float x) { return V4{x}; }
	[[gnu::always_inline]] static V2 splat2(float x) { return V2{x}; }
	[[gnu::always_inline]] static V4 make4(float a, float b, float c, float d) { return V4{a, b, c, d}; }
	[[gnu::always_inline]] static V2 load2(const float* left, const float* right) {
		return V2::LoadCopy(left).LoadToLane<1>(right);
	}
	[[gnu::always_inline]] static void store2(V2 x, float* left, float* right) {
		x.StoreLaneTo<0>(left);
		x.StoreLaneTo<1>(right);
	}
	[[gnu::always_inline]] static float lane(V4 x, std::size_t i) { return x.GetLane(i); }
	[[gnu::always_inline]] static float lane(V2 x, std::size_t i) { return x.GetLane(i); }
	[[gnu::always_inline]] static V4 dup(V2 x) { return V4::Combine(x, x); }
	[[gnu::always_inline]] static V2 fold(V4 x) { return x.GetLow() + x.GetHigh(); }
	[[gnu::always_inline]] static V4 pairs(V4 x) {
		V2 low = x.GetLow();
		return V4::Combine(V2{low.GetLane<0>()}, V2{low.GetLane<1>()});
	}
	[[gnu::always_inline]] static V2 third(V4 x) {
		V2 high = x.GetHigh();
		return V2{high.GetLane<0>()};
	}

	/// The A9's estimate and two Newton steps, as Pack's reciprocal.
	[[gnu::always_inline]] static V4 reciprocal(V4 x) { return neon::reciprocal<2>(x); }

	[[gnu::always_inline]] static V4 exp2(V4 y) { return fast_exp2(y); }

	/// tan(π·fc), fc clamped to [1e-6, 0.49]: next's detail::fast_tan_pi (sine and cosine series on a quarter period,
	/// the cotangent of ½ − fc above ¼).
	[[gnu::always_inline]] static V4 tan_pi(V4 fc) {
		const V4 f = fc.Max(V4{1e-6f}).Min(V4{0.49f});
		const auto upper = f > V4{0.25f};
		const V4 x = upper.Select(V4{0.5f} - f, f) * std::numbers::pi_v<float>;
		const V4 x2 = x * x;
		V4 s{1.f / 6227020800.f};
		s = V4{-1.f / 39916800.f}.MultiplyAdd(x2, s);
		s = V4{1.f / 362880.f}.MultiplyAdd(x2, s);
		s = V4{-1.f / 5040.f}.MultiplyAdd(x2, s);
		s = V4{1.f / 120.f}.MultiplyAdd(x2, s);
		s = V4{-1.f / 6.f}.MultiplyAdd(x2, s);
		s = x.MultiplyAdd(x, x2 * s);
		V4 c{1.f / 479001600.f};
		c = V4{-1.f / 3628800.f}.MultiplyAdd(x2, c);
		c = V4{1.f / 40320.f}.MultiplyAdd(x2, c);
		c = V4{-1.f / 720.f}.MultiplyAdd(x2, c);
		c = V4{1.f / 24.f}.MultiplyAdd(x2, c);
		c = V4{-0.5f}.MultiplyAdd(x2, c);
		c = V4{1.f}.MultiplyAdd(x2, c);
		return upper.Select(c, s) * reciprocal(upper.Select(s, c));
	}

	/// The trapezoidal SVF's step (next's fp::svf_tick), its band-pass.
	template <class V>
	[[gnu::always_inline]] static V tick(V a1, V a2, V a3, V& ic1, V& ic2, V x) {
		const V v3 = x - ic2;
		const V v1 = (a1 * ic1) + (a2 * v3);
		const V v2 = (ic2 + (a2 * ic1)) + (a3 * v3);
		ic1 = (v1 + v1) - ic1;
		ic2 = (v2 + v2) - ic2;
		return v1;
	}
};

/// @brief The trio over NEON, through Argon.
using BandpassTrio = BandpassTrioT<TrioNeonLanes>;

} // namespace deluge::dsp::fp
