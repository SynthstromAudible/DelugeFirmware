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
#include "dsp/core/mode.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/shaping/macro_curves.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::Folder: MI's wavefolders, in float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief The input times `gain`, offset to the curve's middle, read through a wavefolder curve (@ref fold_curve) by
/// Hermite interpolation. A processor; stateless but for its ramp.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// waveshaping_engine.cc, `InterpolateHermite(lut_fold + 1, x·gain + 0.5, 512)`; FOLD_2 reads lut_fold_2, negated, as
/// MI does. The input is clamped to [−1, 1] (NaN taking −1) and `gain` to [0, 0.5], so the read stays inside the
/// curve and its guard points. `gain` ramps per sample. Reads the curves, so build_macro_curves() must have run.
///
/// PARABOLIC is the layered drum's fold instead: above |x| = 1 − F the overshoot, times 2.5 and squared, is folded
/// back, and the whole is scaled by 1 + F: `e = (2.5·max(F − 1 + |x|, 0))²`, `out = (1 + F)·(x − sign(x)·e)`. A closed
/// form, no curve; F is `amount`, ramped per sample, and the input is held to ±2 (NaN taking −2). FOLD and FOLD_2
/// ignore `amount`, as PARABOLIC ignores `gain`.
struct Folder {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief The curve.
	enum class Mode : uint8_t {
		FOLD,      ///< MI's lut_fold: a sine fold windowed into an arctangent.
		FOLD_2,    ///< MI's lut_fold_2: a five-stage analogue folder through a diode, negated.
		PARABOLIC, ///< The layered drum's parabolic fold, its depth `amount`.
	};
	using Modes = ModeList<Mode::FOLD, Mode::FOLD_2, Mode::PARABOLIC>;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 gain = 0.F;         ///< The input's gain into the curve, clamped to [0, 0.5]; NaN takes 0.
		Mode mode = Mode::FOLD; ///< The curve.
		f32 amount = 0.F;       ///< PARABOLIC's F (FOLD/510), clamped to [0, 0.5]; NaN takes 0.
	};

	/// @brief The clamped gain, over V.
	template <class V>
	struct CoefficientsT {
		V gain{};               ///< The gain.
		V amount{};             ///< PARABOLIC's F.
		Mode mode = Mode::FOLD; ///< Shared by every lane.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::gain, &CoefficientsT::amount};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The ramped gain, over V.
	template <class V>
	struct StateT {
		V gain{};   ///< Ramped.
		V amount{}; ///< Ramped.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::gain, &StateT::amount};
	};
	using State = StateT<f32>;

	/// @brief The gain ramp's per-sample step, over V.
	template <class V>
	struct BlockT {
		V gain;   ///< Its step.
		V amount; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped gain.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.gain = settings.gain >= 0.F ? std::min(settings.gain, 0.5F) : 0.F,
		        .amount = settings.amount >= 0.F ? std::min(settings.amount, 0.5F) : 0.F,
		        .mode = settings.mode};
	}

	/// @brief The ramp's step to this block's target over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		const f32 inv_n = ramp_inverse(n);
		return {.gain = ramp_step(c.gain, s.gain, inv_n), .amount = ramp_step(c.amount, s.amount, inv_n)};
	}

	/// @brief One sample over V.
	template <Mode M, class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if constexpr (M == Mode::PARABOLIC) {
			const V amount = ramp_next(s.amount, b.amount);
			static_cast<void>(ramp_next(s.gain, b.gain));
			const V input = min(select(x > V{-2.F}, x, V{-2.F}), V{2.F});
			const V over = (amount - V{1.F}) + abs(input);
			const V t = over * V{2.5F};
			const V e = select(over > V{0.F}, t * t, V{0.F});
			const V folded = input - select(input < V{0.F}, V{0.F} - e, e);
			return (amount + V{1.F}) * folded;
		}
		else {
			return curve_fold<M>(b, s, x);
		}
	}

	/// @brief Moves @p s on one sample exactly as step does (the amount's ramp, then the gain's, in every mode),
	/// computing no output: SampleLanes' hook.
	template <class V>
	[[gnu::always_inline]] static void advance(const BlockT<V>& b, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_cast<void>(ramp_next(s.amount, b.amount));
		static_cast<void>(ramp_next(s.gain, b.gain));
	}

private:
	/// FOLD and FOLD_2: the curve read by Hermite interpolation.
	template <Mode M, class V>
	[[nodiscard]] [[gnu::always_inline]] static V curve_fold(const BlockT<V>& b, StateT<V>& s, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_cast<void>(ramp_next(s.amount, b.amount));
		const f32* curve = fold_curves() + (M == Mode::FOLD ? 0 : kFoldCurveSize);
		const V input = min(select(x > V{-1.F}, x, V{-1.F}), V{1.F});
		const V index = ((input * ramp_next(s.gain, b.gain)) + V{0.5F}) * V{512.F};
		const V integral = trunc_nonnegative(index);
		const V f = index - integral;
		// Hermite through points integral − 1 … integral + 2 of the curve read from its second point (`lut + 1`).
		const V xm1 = gather(curve, integral);
		const V x0 = gather(curve, integral + V{1.F});
		const V x1 = gather(curve, integral + V{2.F});
		const V x2 = gather(curve, integral + V{3.F});
		const V c = (x1 - xm1) * V{0.5F};
		const V v = x0 - x1;
		const V w = c + v;
		const V a = (w + v) + ((x2 - x0) * V{0.5F});
		const V b_neg = w + a;
		const V out = ((((a * f) - b_neg) * f) + c) * f + x0;
		if constexpr (M == Mode::FOLD_2) {
			return V{0.F} - out;
		}
		else {
			return out;
		}
	}
};

static_assert(processor_kernel<Folder>);

} // namespace deluge::dsp::fp
