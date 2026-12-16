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

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/types.h"

#include <cstdint>
#include <type_traits>

/// @file
/// @brief Wavefolder: the voice's pre-filter wavefolder, as a processor kernel.

namespace deluge::dsp::fixed {

/// @brief Folds the signal back on itself the further it is driven: the input, scaled by the fold amount, goes through
/// the cubic 3x − 8x³ twice, which flips the wave around zero more times the harder it is driven.
/// @details Stateless and per-sample, so it runs in place on a mono buffer or on an interleaved stereo one alike. The
/// output is shifted down by 7 to compensate for the fold's gain.
struct Wavefolder {
	using value_type = Q<31>; ///< A sample.
	using step_type = Q<31>;  ///< One sample per step.

	/// @brief The fold amount.
	struct Settings {
		/// Q31: 0 folds least (a floor of 0.1 always applies), full scale most. The voice passes LOCAL_FOLD's final
		/// value, and renders the folder only when that is above 0.
		Q<31> amount{};
	};
	/// @brief The gain the amount sets.
	struct Coefficients {
		Q<24> drive{}; ///< The fold amount plus the floor, saturated at 1 as Q31, read as Q24: 12.8 to 128.
	};
	/// @brief No state: each sample folds alone.
	struct State {};

	/// @brief The gain for @p s.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& s) {
		return {.drive = reinterpret_bits<Q<24>>(add_sat(s.amount, kMinimumDrive))};
	}

	/// @brief One sample through the fold, Q31, 7 bits down.
	[[nodiscard, gnu::always_inline]] static Q<31> step(const Coefficients& c, const EmptyBlock& /*b*/, State& /*s*/,
	                                                    Q<31> x) {
		// The sample times the gain, Q23, saturated as it is reformatted to Q31
		const auto driven = as_clamp_then_shift<Q<31>>(mul(c.drive, x));
		return scale_shr_floor<7>(fold(driven));
	}

	/// @brief The fold curve: 3x − 8x³ applied twice, x in Q31 with full scale as 1.
	/// @details Each product of Q31 values is Q30, reformatted back to Q31. The reformats and the final ×4 wrap modulo
	/// 2^32 at full scale, as the target's shifts do.
	[[nodiscard, gnu::always_inline]] static Q<31> fold(Q<31> x) { return cubic(cubic(x)); }

private:
	/// @brief 3x − 8x³, Q31.
	[[nodiscard, gnu::always_inline]] static Q<31> cubic(Q<31> x) {
		const auto x2 = mul_as_wrap<Q<31>>(x, x);
		const auto x3 = mul_as_wrap<Q<31>>(x2, x);
		// ¾x at Q30 less x³'s Q31 bits read as Q30 (2x³): ¾x − 2x³, which × 4 is the curve
		const Q<30> quarter = sub_wrap(mul(kThreeFourths, x), reinterpret_bits<Q<30>>(x3));
		return as_wrap<Q<31>>(scale_shl_wrap<2>(quarter));
	}

	// 0.1 and ¾ of full scale (2^31 − 1), truncated: q<31> rounds the fraction of 2^31 instead, a word higher, so
	// the words are spelt out.
	static constexpr Q<31> kMinimumDrive = Q<31>::from_raw(static_cast<int32_t>(0.1 * 2147483647.0));  ///< 0.1.
	static constexpr Q<31> kThreeFourths = Q<31>::from_raw(static_cast<int32_t>(0.75 * 2147483647.0)); ///< ¾.
	static_assert(kMinimumDrive.raw() == 214748364 && kThreeFourths.raw() == 1610612735);
};

static_assert(processor_kernel<Wavefolder>);
static_assert(!std::is_polymorphic_v<Wavefolder>);

} // namespace deluge::dsp::fixed
