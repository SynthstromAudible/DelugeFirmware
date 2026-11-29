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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::ChamberlinSvf: a Chamberlin state-variable filter whose cutoff is an input, swept per sample.
namespace deluge::dsp::fp {

/// @brief The layered drum's noise filter: a Chamberlin SVF with its cutoff control an input signal, so a modulator
/// sweeps it sample by sample. A mixer: (audio x, cutoff control c).
/// @details Per sample: `cc = clamp(c, 0, 1)`, `f = scale·cc² + floor`,
/// `g = gain_at_0 + (gain_at_1 − gain_at_0)·cc²`; then `hp = g·x − lp − damping·bp`, `bp += f·hp`, `lp += f·bp`, and
/// the mode's tap. Why not fp::Svf: its coefficients are per block and need a tangent; this one's map from control to
/// coefficient is a polynomial, cheap per sample, and the sound is the Chamberlin's. The scale and floor depend on the
/// rate (the voicing converts the layer's, at 24 kHz). The coefficient is held below the Chamberlin's stability bound
/// √(4 + damping²) − damping (at 95 % of it), so no setting makes it diverge.
struct ChamberlinSvf {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief The tap.
	enum class Mode : uint8_t {
		LOW,  ///< The low-pass.
		BAND, ///< The band-pass.
		HIGH, ///< The high-pass.
	};
	using Modes = ModeList<Mode::LOW, Mode::BAND, Mode::HIGH>;

	/// @brief What the owner sets, once per block. NaN takes each lower bound.
	struct Settings {
		f32 damping = 0.5F;                ///< The band-pass feedback, [0.05, 2].
		f32 coefficient_scale = 1.17033F;  ///< f's slope over cc², [0, 2].
		f32 coefficient_floor = 0.005236F; ///< f at cc 0, [0, 0.5].
		f32 gain_at_0 = 0.487F;            ///< The input gain at cc 0, [0, 4].
		f32 gain_at_1 = 0.414F;            ///< The input gain at cc 1, [0, 4].
		Mode mode = Mode::LOW;             ///< The tap.
	};

	/// @brief The block's terms, over V.
	template <class V>
	struct CoefficientsT {
		V damping{}; ///< The band-pass feedback.
		V scale{};   ///< f's slope over cc².
		V floor{};   ///< f at cc 0.
		V gain_0{};  ///< The input gain at cc 0.
		V gain_d{};  ///< gain_at_1 − gain_at_0.
		Mode mode = Mode::LOW;
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::damping, &CoefficientsT::scale, &CoefficientsT::floor,
		                                          &CoefficientsT::gain_0, &CoefficientsT::gain_d};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The two integrators, over V. StateT{} is silent.
	template <class V>
	struct StateT {
		V bp{}; ///< The band-pass integrator.
		V lp{}; ///< The low-pass integrator.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::bp, &StateT::lp};
	};
	using State = StateT<f32>;

	/// @brief The clamped settings, the coefficient's largest value held inside the stability bound.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 q = clamp(settings.damping, 0.05F, 2.F);
		const f32 floor = clamp(settings.coefficient_floor, 0.F, 0.5F);
		const f32 most = 0.95F * (std::sqrt(4.F + (q * q)) - q);
		const f32 g0 = clamp(settings.gain_at_0, 0.F, 4.F);
		return {.damping = q,
		        .scale = std::min(clamp(settings.coefficient_scale, 0.F, 2.F), most - floor),
		        .floor = floor,
		        .gain_0 = g0,
		        .gain_d = clamp(settings.gain_at_1, 0.F, 4.F) - g0,
		        .mode = settings.mode};
	}

	/// @brief One sample over V: audio @p x, cutoff control @p cutoff (NaN takes 0).
	template <Mode M, class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/, StateT<V>& s,
	                                                   std::type_identity_t<V> x, std::type_identity_t<V> cutoff) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V cc = min(select(cutoff > V{0.F}, cutoff, V{0.F}), V{1.F});
		const V c2 = cc * cc;
		const V f = (c2 * c.scale) + c.floor;
		const V g = (c.gain_d * c2) + c.gain_0;
		const V hp = ((g * x) - s.lp) - (s.bp * c.damping);
		const V bp = (f * hp) + s.bp;
		const V lp = (f * bp) + s.lp;
		s.bp = bp;
		s.lp = lp;
		if constexpr (M == Mode::LOW) {
			return lp;
		}
		else if constexpr (M == Mode::BAND) {
			return bp;
		}
		else {
			return hp;
		}
	}

private:
	/// @p x clamped to [@p lo, @p hi]; NaN takes @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return std::min(x >= lo ? x : lo, hi); }
};

static_assert(mixer_kernel<ChamberlinSvf>);

} // namespace deluge::dsp::fp
