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
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::Bore: the layered drum's tube, a two-section waveguide over four lines its owner holds.
namespace deluge::dsp::fp {

/// @brief The layered drum's tube: a bore of two sections, A (D/2 each way) from the driven end to a junction and B
/// (D/4 each way) from the junction to the far end. A processor (input: the send) over owner-held Memory, four lines
/// per lane.
/// @details Per sample:
/// - **Driven end.** u = 0.708·send + drive_pole·u⁻¹; v = cubic_clip(0.328·u − reflection·A_back[D/2]) into A_fwd.
///   The clip bounds the bore's energy: it never self-oscillates, however loud the send.
/// - **A–B junction.** Kelly–Lochbaum with a one-pole low-passed reflection k(z) = −0.891·(1 − g)/(1 − g·z⁻¹),
///   g = junction_pole: J = A_fwd[D/2] − B_back[D/4] + g·J⁻¹, back into A k·J + B_back[D/4], on into B
///   0.4467·(k·J + A_fwd[D/2]).
/// - **Far end.** An inverting reflection through a two-pole low-pass, both poles at far_pole p:
///   H(z) = far_gain·z⁻¹/(1 − 2p·z⁻¹ + p²·z⁻²), far_gain < 0, p at most 0.995. Its DC gain far_gain/(1 − p)² is
///   held to [−1, 1], so the far end never reflects more than it receives.
/// - **Output.** 1.995·(far-end pressure + junction pressure into A).
///
/// The settings are physical (the voicing derives them from DECAY and BODY). The period D glides as the layered drum's
/// resonator glides: each block re-aims a per-sample step of (target − D)·min(1/τ, 1/n). A lane with nothing written
/// (fresh, or parked) starts D at its target.
///
/// **Unwritten memory.** Each section counts the samples written to its lines (`filled`) and reads a tap older than
/// that as 0.
///
/// **The lines.** D is held to [8, 2·(line_length − 4)] per block, and each read, per sample, to its own line, so a
/// Memory shorter than the settings promise can't be read outside. Section B's lines need half section A's length.
template <delay::Layout L = delay::Layout::CONTIGUOUS>
struct Bore {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief The owner's lines: both directions of each section.
	struct Memory {
		delay::Line a_fwd;  ///< Section A, toward the junction (at least D/2 + 4).
		delay::Line a_back; ///< Section A, toward the driven end (as a_fwd).
		delay::Line b_fwd;  ///< Section B, toward the far end (at least D/4 + 4).
		delay::Line b_back; ///< Section B, toward the junction (as b_fwd).
		/// Whether all four lines are there and their indices are exact in a float.
		[[nodiscard]] bool valid() const {
			constexpr uint32_t kLongest = 1U << 22;
			const auto ok = [](const delay::Line& l) {
				return l.data != nullptr && l.length >= 8 && l.length <= kLongest;
			};
			return ok(a_fwd) && ok(a_back) && ok(b_fwd) && ok(b_back) && a_fwd.length == a_back.length
			       && b_fwd.length == b_back.length;
		}
	};

	/// @brief What the owner sets, once per block, in physical terms. NaN takes each lower bound.
	struct Settings {
		f32 period = 480.f;         ///< D in samples, [8, 2·(line_length − 4)].
		f32 reflection = 0.9f;      ///< The driven end's reflection 1 − λ, [0, 1].
		f32 drive_pole = 0.767f;    ///< The driven end's one-pole, [0, 0.9999].
		f32 junction_pole = 0.5f;   ///< The junction reflection's low-pass pole g, [0, 0.9999].
		f32 far_pole = 0.9f;        ///< The far end's double pole p, [0, 0.995].
		f32 far_gain = -0.01f;      ///< The far end's feed-forward gain, its DC gain held to [−1, 1]: ±(1 − p)².
		f32 glide_samples = 7680.f; ///< D's glide time constant in samples, at least 1.
		f32 line_length = 1200.f;   ///< Memory::a_fwd's and a_back's length, [8, 2^22].
	};

	/// @brief The block's targets and terms, over V.
	template <class V>
	struct CoefficientsT {
		V period{};        ///< D's target.
		V reflection{};    ///< 1 − λ.
		V drive_pole{};    ///< The driven end's pole.
		V junction_pole{}; ///< g.
		V junction_k{};    ///< −0.891·(1 − g).
		V far_a1{};        ///< −2p.
		V far_a2{};        ///< p².
		V far_gain{};      ///< The far end's feed-forward gain.
		V glide{};         ///< 1/τ.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::period,        &CoefficientsT::reflection, &CoefficientsT::drive_pole,
		               &CoefficientsT::junction_pole, &CoefficientsT::junction_k, &CoefficientsT::far_a1,
		               &CoefficientsT::far_a2,        &CoefficientsT::far_gain,   &CoefficientsT::glide};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief D, the filters' states, the lines' write indices and fill counts, over V. StateT{} is a silent bore with
	/// nothing written.
	template <class V>
	struct StateT {
		V period{};   ///< D, gliding.
		V drive{};    ///< u⁻¹.
		V junction{}; ///< J⁻¹.
		V far_z1{};   ///< The far end's first state.
		V far_z2{};   ///< The far end's second state.
		V a_index{};  ///< Section A's write index.
		V b_index{};  ///< Section B's write index.
		V a_filled{}; ///< Samples written to section A, up to its length.
		V b_filled{}; ///< Samples written to section B, up to its length.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&StateT::period,  &StateT::drive,   &StateT::junction, &StateT::far_z1,  &StateT::far_z2,
		               &StateT::a_index, &StateT::b_index, &StateT::a_filled, &StateT::b_filled};
	};
	using State = StateT<f32>;

	/// @brief D's per-sample step, over V.
	template <class V>
	struct BlockT {
		V period; ///< D's step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings and the block's derived terms.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 length = clamp(settings.line_length, 8.f, 4194304.f);
		const f32 g = clamp(settings.junction_pole, 0.f, 0.9999f);
		const f32 p = clamp(settings.far_pole, 0.f, kFarPoleMost);
		const f32 a1 = -2.f * p;
		const f32 a2 = p * p;
		// The DC gain's bound from the coefficients as rounded, so far_gain/(1 + a1 + a2) is within ±1 as computed.
		const f32 bound = (1.f + a1) + a2;
		return {.period = clamp(settings.period, 8.f, 2.f * (length - 4.f)),
		        .reflection = clamp(settings.reflection, 0.f, 1.f),
		        .drive_pole = clamp(settings.drive_pole, 0.f, 0.9999f),
		        .junction_pole = g,
		        .junction_k = -0.891250908f * (1.f - g),
		        .far_a1 = a1,
		        .far_a2 = a2,
		        .far_gain = clamp(settings.far_gain, -bound, bound),
		        .glide = 1.f / clamp(settings.glide_samples, 1.f, 1e9f)};
	}

	/// @brief D's step for a block of @p n samples, never passing its target. A lane with nothing written starts at
	/// the target.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		s.period = select(s.a_filled < V{1.f}, c.period, s.period);
		return {.period = (c.period - s.period) * min(c.glide, V{ramp_inverse(n)})};
	}

	/// @brief One sample over V: the send @p x.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x, const Memory& m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V one{1.f};
		const V a_length{static_cast<f32>(m.a_fwd.length)};
		const V b_length{static_cast<f32>(m.b_fwd.length)};
		const V d = ramp_next(s.period, b.period);
		const V da = min(d * V{0.5f}, a_length - V{2.f});
		const V db = min(d * V{0.25f}, b_length - V{2.f});

		// Taps older than the samples written read 0; a full line has written them all.
		const V a_oldest = select(s.a_filled >= a_length, a_length, s.a_filled);
		const V b_oldest = select(s.b_filled >= b_length, b_length, s.b_filled);
		const V a_even = delay::read_linear_written<L>(m.a_fwd, s.a_index, da, a_oldest);
		const V a_odd = delay::read_linear_written<L>(m.a_back, s.a_index, da, a_oldest);
		const V b_even = delay::read_linear_written<L>(m.b_fwd, s.b_index, db, b_oldest);
		const V b_odd = delay::read_linear_written<L>(m.b_back, s.b_index, db, b_oldest);

		// The driven end.
		const V u = (c.drive_pole * s.drive) + (detail::finite_or_zero(x) * V{kInputGain});
		const V driven = detail::cubic_clip((V{kDriveGain} * u) - (a_odd * c.reflection));
		// The junction.
		const V junction = ((c.junction_pole * s.junction) + a_even) - b_odd;
		const V scattered = c.junction_k * junction;
		const V into_a = scattered + b_odd;
		const V into_b = scattered + a_even;
		// The far end.
		const V far_out = s.far_z1 * c.far_gain;
		const V far_feedback = (V{0.f} - (c.far_a2 * s.far_z2)) - (c.far_a1 * s.far_z1);

		s.drive = u;
		s.junction = junction;
		s.far_z2 = s.far_z1;
		s.far_z1 = far_feedback + b_even;
		delay::write<L>(m.a_fwd, s.a_index, driven);
		delay::write<L>(m.a_back, s.a_index, into_a);
		delay::write<L>(m.b_back, s.b_index, far_out);
		delay::write<L>(m.b_fwd, s.b_index, into_b * V{kJunctionGain});
		s.a_index = delay::step_back(m.a_fwd, s.a_index);
		s.b_index = delay::step_back(m.b_fwd, s.b_index);
		s.a_filled = min(s.a_filled + one, a_length);
		s.b_filled = min(s.b_filled + one, b_length);
		return ((far_out + b_even) + into_a) * V{kOutputGain};
	}

private:
	/// The far end's highest pole. Rounding p² in a float moves the double pole apart by about √(p²·2^-24): at 0.9999
	/// that pushes one outside the unit circle, at 0.995 it leaves 20 times the margin. The voicing's lowest far-end
	/// cutoff is a pole of 0.973 at 48 kHz (0.993 at 192 kHz).
	static constexpr f32 kFarPoleMost = 0.995f;
	static constexpr f32 kInputGain = 0.707945764f;    ///< −3 dB into the driven end.
	static constexpr f32 kDriveGain = 0.32788083f;     ///< The driven end's gain into the clip.
	static constexpr f32 kJunctionGain = 0.446683586f; ///< −7 dB on the transmission into section B.
	static constexpr f32 kOutputGain = 1.99526227f;    ///< +6 dB on the output.

	/// @p x clamped to [@p lo, @p hi]; NaN takes @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return std::min(x >= lo ? x : lo, hi); }
};

} // namespace deluge::dsp::fp
