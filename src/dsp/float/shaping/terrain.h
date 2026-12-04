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
/// @brief fp::Terrain: MI's formula wave terrains, a height z = f(x, y) read along a path, in float, written once
/// over its value type.
namespace deluge::dsp::fp {

/// @brief The height of terrain `terrain` at (x, y), interpolated between the two neighbouring terrains by the index's
/// fraction. A mixer: its two inputs are x and y, each clamped to [−1, 1] (NaN taking −1). Stateless but for its ramp.
/// @details Heavily based on Mutable Instruments' code, copyright 2021 Emilie Gillet (MIT License): MI's
/// wave_terrain_engine.cc, `Terrain()` cases 0–4, its Sine as @ref sine_unit and its divisions by @ref reciprocal.
/// All five terrains are evaluated each sample and the two neighbours selected per lane. The index is clamped to
/// [0, 4]: MI's terrains 5–7 read its wavetable ROM and come with the wavetable family; the indices stay reserved.
/// `terrain` ramps per sample.
struct Terrain {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// The highest index: the formula terrains end at 4 (5–7 reserved for the wavetable terrains).
	static constexpr f32 kHighest = 4.F;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 terrain = 0.F; ///< The terrain index, clamped to [0, 4]; NaN takes 0.
	};

	/// @brief The clamped index, over V.
	template <class V>
	struct CoefficientsT {
		V terrain{}; ///< The index.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::terrain};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The ramped index, over V.
	template <class V>
	struct StateT {
		V terrain{}; ///< Ramped.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::terrain};
	};
	using State = StateT<f32>;

	/// @brief The index ramp's per-sample step, over V.
	template <class V>
	struct BlockT {
		V terrain; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped index.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.terrain = settings.terrain >= 0.F ? std::min(settings.terrain, kHighest) : 0.F};
	}

	/// @brief The ramp's step to this block's target over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		return {.terrain = ramp_step(c.terrain, s.terrain, ramp_inverse(n))};
	}

	/// @brief One sample over V: the height at (@p x_in, @p y_in).
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x_in, std::type_identity_t<V> y_in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V x = unit(x_in);
		const V y = unit(y_in);
		const V z = ramp_next(s.terrain, b.terrain);
		const V integral = min(trunc_nonnegative(z), V{kHighest});
		const V fractional = z - integral;

		const V k{4.F};
		const V xy = x * y;
		const V xy2 = xy * xy;
		const V t0 =
		    (squash(sine_unit(k + (x * V{1.273F})), V{2.F}) - sine_unit(k + ((y * (x + V{1.571F})) * V{0.637F})))
		    * V{0.57F};
		const V t1 = sine_unit(k + ((sine_unit(k + ((x + y) * V{0.637F})) * reciprocal(V{0.2F} + xy2)) * V{0.159F}));
		const V t2 = sine_unit(k + ((sine_unit(k + (V{2.387F} * xy)) * reciprocal(V{0.350F} + xy2)) * V{0.159F}));
		const V xys = (x - V{0.25F}) * (y + V{0.25F});
		const V t3 = sine_unit(k + ((xy * reciprocal(V{2.F} + abs(V{5.F} * xys))) * V{6.366F}));
		const V t4 = sine_unit(((V{0.159F} * reciprocal(V{0.170F} + abs(y - V{0.25F})))
		                        + (V{0.477F} * reciprocal(V{0.350F} + abs((x + V{0.5F}) * (y + V{1.5F})))))
		                       + k);

		const V z0 = pick(integral, t0, t1, t2, t3, t4);
		const V z1 = pick(min(integral + V{1.F}, V{kHighest}), t0, t1, t2, t3, t4);
		return z0 + ((z1 - z0) * fractional);
	}

private:
	/// @brief @p v within [−1, 1], NaN taking −1.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V unit(V v) {
		return min(select(v > V{-1.F}, v, V{-1.F}), V{1.F});
	}

	/// @brief MI's Squash: (x·a)/(1 + |x·a|).
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V squash(V x, V a) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V xa = x * a;
		return xa * reciprocal(V{1.F} + abs(xa));
	}

	/// @brief Terrain @p index's height of the five, per lane.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V pick(V index, V t0, V t1, V t2, V t3, V t4) {
		return select(index < V{0.5F}, t0,
		              select(index < V{1.5F}, t1, select(index < V{2.5F}, t2, select(index < V{3.5F}, t3, t4))));
	}
};

static_assert(mixer_kernel<Terrain>);

} // namespace deluge::dsp::fp
