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
#include "dsp/float/math/sine.h"

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::SinePm: a sine with a phase-modulation input, in float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief sin(2π·(phase + x)) for an input x in cycles, then the phase advances by the frequency. A processor: its
/// input is the phase modulation, clamped to ±512 cycles (NaN taking −512). Heavily based on Mutable Instruments'
/// code, copyright 2016 Emilie Gillet (MIT License): MI's SinePM, read as @ref sine_unit. Serves MI's FM
/// sub-oscillator and any plain sine path (fed zero). The frequency ramps per sample (@ref ramp_next).
struct SinePm {
	using value_type = f32; ///< A sample, within ±1.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 frequency = 0.01F; ///< f/fs, clamped to [1e-6, 0.5]; NaN takes the lower bound.
	};

	/// @brief The clamped frequency, over V.
	template <class V>
	struct CoefficientsT {
		V frequency{}; ///< f/fs.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::frequency};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The phase and the ramped frequency, over V.
	template <class V>
	struct StateT {
		V phase{};          ///< In [0, 1).
		V frequency{0.01F}; ///< The ramped frequency.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::phase, &StateT::frequency};
	};
	using State = StateT<f32>;

	/// @brief The frequency's per-sample step, over V.
	template <class V>
	struct BlockT {
		V frequency; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped frequency.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.frequency = settings.frequency >= 1e-6F ? std::min(settings.frequency, 0.5F) : 1e-6F};
	}

	/// @brief The frequency's step to this block's target over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		return {.frequency = ramp_step(c.frequency, s.frequency, ramp_inverse(n))};
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr f32 kLimit = 512.F;
		const V pm = min(select(x > V{-kLimit}, x, V{-kLimit}), V{kLimit});
		const V out = sine_unit(s.phase + pm);
		const V frequency = ramp_next(s.frequency, b.frequency);
		const V phase = s.phase + frequency;
		s.phase = select(phase >= V{1.F}, phase - V{1.F}, phase);
		return out;
	}
};

static_assert(processor_kernel<SinePm>);

} // namespace deluge::dsp::fp
