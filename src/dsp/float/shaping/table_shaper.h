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
#include "dsp/float/shaping/macro_curves.h"

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::TableShaper: MI's waveshaper, a morph across five curves, in float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief The input read through two adjacent waveshaper curves (@ref ws_curve) and crossfaded by `shape`: inverse
/// tan at 0, then inverse sin, linear, bump and double bump at 1. A processor; stateless but for its ramp.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// waveshaping_engine.cc, index 127·x + 128, the curve pair chosen by shape·3.9999, linear in both. The input is
/// clamped to [−1, 1] (NaN taking −1). `shape` ramps per sample. Reads the curves, so build_macro_curves() must have
/// run.
struct TableShaper {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 shape = 0.F; ///< The morph, clamped to [0, 1]; NaN takes 0.
	};

	/// @brief The clamped shape, over V.
	template <class V>
	struct CoefficientsT {
		V shape{}; ///< The morph.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::shape};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The ramped shape, over V.
	template <class V>
	struct StateT {
		V shape{}; ///< Ramped.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::shape};
	};
	using State = StateT<f32>;

	/// @brief The shape ramp's per-sample step, over V.
	template <class V>
	struct BlockT {
		V shape; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped shape.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.shape = settings.shape >= 0.F ? std::min(settings.shape, 1.F) : 0.F};
	}

	/// @brief The ramp's step to this block's target over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		return {.shape = ramp_step(c.shape, s.shape, ramp_inverse(n))};
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32* curves = ws_curves();
		const V input = min(select(x > V{-1.F}, x, V{-1.F}), V{1.F});
		const V shape = ramp_next(s.shape, b.shape) * V{3.9999F};
		const V shape_integral = trunc_nonnegative(shape);
		const V shape_fractional = shape - shape_integral;
		const V index = (V{127.F} * input) + V{128.F};
		const V index_integral = trunc_nonnegative(index);
		const V index_fractional = index - index_integral;
		const V first = (shape_integral * V{static_cast<f32>(kWsCurveSize)}) + index_integral;
		const V second = first + V{static_cast<f32>(kWsCurveSize)};
		const V x0 = gather(curves, first);
		const V x1 = gather(curves, first + V{1.F});
		const V y0 = gather(curves, second);
		const V y1 = gather(curves, second + V{1.F});
		const V on_first = x0 + ((x1 - x0) * index_fractional);
		const V on_second = y0 + ((y1 - y0) * index_fractional);
		return on_first + ((on_second - on_first) * shape_fractional);
	}

	/// @brief Moves @p s on one sample exactly as step does (its shape's ramp), computing no output: SampleLanes' hook.
	template <class V>
	[[gnu::always_inline]] static void advance(const BlockT<V>& b, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_cast<void>(ramp_next(s.shape, b.shape));
	}
};

static_assert(processor_kernel<TableShaper>);

} // namespace deluge::dsp::fp
