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

#include <algorithm>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::DcBlocker: a one-pole, one-zero DC blocker, in float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief y = pole·y + x − x_prev: a zero at DC and a pole just inside it, so DC decays with time constant
/// 1/(1 − pole) samples and the audio band passes. Heavily based on Mutable Instruments' code, copyright 2015 Emilie
/// Gillet (MIT License): stmlib's DCBlocker, whose pole MI's modal resonator sets to 1 − 20/fs.
struct DcBlocker {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets.
	struct Settings {
		f32 pole = 1.f - (20.f / 44100.f); ///< Clamped to [0.9, 0.99999]; NaN takes 0.9.
	};

	/// @brief The pole, over V.
	template <class V>
	struct CoefficientsT {
		V pole{}; ///< The feedback.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::pole};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The last input and output, over V. StateT{} is silence.
	template <class V>
	struct StateT {
		V x{}; ///< The last input.
		V y{}; ///< The last output.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::x, &StateT::y};
	};
	using State = StateT<f32>;

	/// @brief The coefficients for @p settings.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		constexpr f32 kLowest = 0.9f;
		constexpr f32 kHighest = 0.99999f;
		const f32 requested = settings.pole >= kLowest ? settings.pole : kLowest; // NaN takes the lower bound
		return {.pole = std::min(requested, kHighest)};
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V y = (c.pole * s.y) + (x - s.x);
		s.x = x;
		s.y = y;
		return y;
	}
};

static_assert(processor_kernel<DcBlocker>);

} // namespace deluge::dsp::fp
