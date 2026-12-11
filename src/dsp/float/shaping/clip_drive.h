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

#include "dsp/core/kernel.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::ClipDrive: the layered drum's DRIVE stage, a dry/wet mix with a hard clip at ±2.016.
namespace deluge::dsp::fp {

/// @brief `out = (1 − d)·x + d·2.016·clamp(x·(1 + 0.4125·d), ±1)`: the layered drum's DRIVE. A processor; stateless but
/// for its ramp.
/// @details A hard clip at ±2.016, not a soft knee: that is the stage's sound. The drive d ramps per sample; the input
/// is held to ±4 (NaN taking −4).
struct ClipDrive {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 drive = 0.F; ///< d, [0, 1]; NaN takes 0.
	};

	/// @brief The clamped drive, over V.
	template <class V>
	struct CoefficientsT {
		V drive{}; ///< d's target.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::drive};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The ramped drive, over V.
	template <class V>
	struct StateT {
		V drive{}; ///< d, ramping.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::drive};
	};
	using State = StateT<f32>;

	/// @brief The ramp's per-sample step, over V.
	template <class V>
	struct BlockT {
		V drive; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped drive.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.drive = settings.drive >= 0.F ? std::min(settings.drive, 1.F) : 0.F};
	}

	/// @brief The ramp's step to this block's target over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		return {.drive = ramp_step(c.drive, s.drive, ramp_inverse(n))};
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V d = ramp_next(s.drive, b.drive);
		const V input = min(select(x > V{-4.F}, x, V{-4.F}), V{4.F});
		const V pushed = input * ((d * V{0.412537575F}) + V{1.F});
		const V clipped = min(select(pushed > V{-1.F}, pushed, V{-1.F}), V{1.F});
		return (d * (clipped * V{2.016F})) + (input * (V{1.F} - d));
	}

	/// @brief Moves @p s on one sample exactly as step does (its ramp), computing no output: SampleLanes' hook.
	template <class V>
	[[gnu::always_inline]] static void advance(const BlockT<V>& b, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_cast<void>(ramp_next(s.drive, b.drive));
	}
};

static_assert(processor_kernel<ClipDrive>);

} // namespace deluge::dsp::fp
