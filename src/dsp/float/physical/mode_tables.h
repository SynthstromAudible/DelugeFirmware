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

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/sine.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/physical/modal_voice.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

/// @file
/// @brief The modal resonator's shapes (string, bar, marimba bar, membrane, plate, bell) as mode tables, and the
/// voicing that turns the resonator's macros into a fp::ModalVoice's settings: the shape morphed by structure, each
/// mode's decay from the decay and the material, its level from the brightness and the strike point.
namespace deluge::dsp::fp::modes {

/// @brief The shapes, in morph order.
enum class Shape : uint8_t {
	String,   ///< Harmonic: n.
	Bar,      ///< A free-free beam (a glockenspiel or xylophone bar untuned): (βₙ/β₁)², 1 : 2.756 : 5.404 …
	Marimba,  ///< A marimba bar, undercut to 1 : 4 : 10, the bar's spacing above.
	Membrane, ///< An ideal circular membrane: the Bessel zeros jₘₙ/j₀₁, 1 : 1.593 : 2.136 …
	Plate,    ///< A simply supported rectangular plate, sides 1 : √2: (m² + 2n²)/3.
	Bell,     ///< A church bell (Rossing's partials over the prime): hum 0.5, prime 1, tierce 1.183, quint 1.506 …
};
inline constexpr std::size_t kShapes = 6;
inline constexpr std::size_t kTableModes = kModalModes;
static_assert(kTableModes == 16);

/// @brief Each shape's modes as log₂ of their ratio to the shape's reference mode (the bell's prime, the rest's first),
/// generated from the formulas above; the bell's past its twelfth partial continue its last spacing.
inline constexpr std::array<std::array<f32, kTableModes>, kShapes> kLog2Ratio{{
    {0.000000f, 1.000000f, 1.584963f, 2.000000f, 2.321928f, 2.584963f, 2.807355f, 3.000000f, 3.169925f, 3.321928f,
     3.459432f, 3.584963f, 3.700440f, 3.807355f, 3.906891f, 4.000000f},
    {0.000000f, 1.462858f, 2.434006f, 3.159137f, 3.738150f, 4.220166f, 4.633068f, 4.994213f, 5.315142f, 5.603922f,
     5.866411f, 6.106999f, 6.329062f, 6.535249f, 6.727680f, 6.908075f},
    {0.000000f, 2.000000f, 3.321928f, 4.047059f, 4.626073f, 5.108089f, 5.520991f, 5.882135f, 6.203064f, 6.491844f,
     6.754333f, 6.994922f, 7.216984f, 7.423171f, 7.615602f, 7.795998f},
    {0.000000f, 0.672054f, 1.094607f, 1.198756f, 1.407661f, 1.544631f, 1.657852f, 1.807415f, 1.847389f, 1.866888f,
     2.021100f, 2.046749f, 2.080807f, 2.201961f, 2.204783f, 2.293747f},
    {0.000000f, 1.000000f, 1.584963f, 1.874469f, 2.000000f, 2.502500f, 2.584963f, 2.662965f, 2.874469f, 3.000000f,
     3.169925f, 3.459432f, 3.502500f, 3.584963f, 3.662965f, 3.772590f},
    {-1.000000f, 0.000000f, 0.242450f, 0.590722f, 1.000000f, 1.329985f, 1.412511f, 1.590243f, 2.058663f, 2.441749f,
     2.764686f, 3.038261f, 3.268135f, 3.466366f, 3.640621f, 3.796079f},
}};

/// @brief Each shape's modes' relative strengths before the brightness and position: 1/√n, the bell's from its
/// strong hum, prime, tierce and nominal.
/// @brief Each shape's modes' strengths before the brightness and the strike point: 1/√n, the bell's from its strong
/// hum, prime, tierce and nominal.
inline constexpr std::array<std::array<f32, kTableModes>, kShapes> kAmplitude = [] {
	constexpr std::array<f32, kTableModes> kRootFall{1.f,       0.707107f, std::numbers::inv_sqrt3_v<f32>,
	                                                 0.5f,      0.447214f, 0.408248f,
	                                                 0.377964f, 0.353553f, 0.333333f,
	                                                 0.316228f, 0.301511f, 0.288675f,
	                                                 0.27735f,  0.267261f, 0.258199f,
	                                                 0.25f};
	constexpr std::array<f32, kTableModes> kBell{0.8f, 1.f,   0.9f, 0.5f,  1.f,   0.4f, 0.4f,  0.35f,
	                                             0.3f, 0.25f, 0.2f, 0.15f, 0.12f, 0.1f, 0.08f, 0.06f};
	return std::array<std::array<f32, kTableModes>, kShapes>{kRootFall, kRootFall, kRootFall,
	                                                         kRootFall, kRootFall, kBell};
}();

/// @brief The modes' gains sum to this before the shape's level, so a strike point or a brightness doesn't move the
/// level.
inline constexpr f32 kGainTotal = 0.5f;

/// @brief Each shape's level, which brings a mallet's strike to the same loudness on every shape: the RMS of the first
/// 8192 samples after a 40-sample mallet at 220 Hz and the default knobs, measured with the gains at kGainTotal
/// (string −19.9, bar −18.0, marimba −17.3, membrane −21.7, plate −20.2, bell −23.1 dB), each brought to −20 dB.
inline constexpr std::array<f32, kShapes> kShapeLevel{0.9898f, 0.7962f, 0.7299f, 1.2123f, 1.0221f, 1.4360f};

/// @return @p v held to [@p lo, @p hi]; NaN takes @p lo.
[[nodiscard]] inline f32 held(f32 v, f32 lo, f32 hi) {
	return std::isnan(v) ? lo : std::clamp(v, lo, hi);
}

/// @return The level at @p structure (0 to 1, NaN 0): its two shapes' levels interpolated as the morph is.
[[nodiscard]] inline f32 shape_level(f32 structure) {
	const f32 s = held(structure, 0.f, 1.f) * static_cast<f32>(kShapes - 1);
	const std::size_t i0 = s < static_cast<f32>(kShapes - 1) ? static_cast<std::size_t>(s) : kShapes - 2;
	const f32 t = s - static_cast<f32>(i0);
	return kShapeLevel[i0] + (t * (kShapeLevel[i0 + 1] - kShapeLevel[i0]));
}

/// @brief 2^@p x for x in [−60, 60], within 4e-6 relative: the nearest whole exponent into the float's exponent bits,
/// a quintic on the rest, in [−½, ½]. No libm.
[[nodiscard, gnu::always_inline]] inline Pack<f32, 4> exp2_fast(Pack<f32, 4> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = Pack<f32, 4>;
	using U = U32Pack<4>;
	const P c = min(max(x, P{-60.f}), P{60.f});
	const U whole = to_int_bits(c + P{60.5f}) - U{60U}; // floor(c + ½): the conversion truncates a positive
	const P f = c - from_int_bits(whole);
	const P p =
	    P{1.f}
	    + (f
	       * (P{std::numbers::ln2_v<f32>}
	          + (f * (P{0.24022651f} + (f * (P{0.05550411f} + (f * (P{0.00961813f} + (f * P{0.00133336f})))))))));
	return from_bits(bits(p) + (whole << 23));
}

/// @brief What the voicing takes.
struct Knobs {
	f32 frequency = 0.005f; ///< The reference mode's f/fs (the bell's prime, the rest's first).
	f32 structure = 0.4f;   ///< 0 to 1 across the shapes, each at k/5; between two, their log ratios interpolated.
	f32 decay = 88200.f;    ///< The reference mode's T60, in samples.
	f32 material = 0.5f;    ///< 0 (glass, metal: every mode rings) to 1 (wood: the high modes die fast).
	f32 brightness = 0.5f;  ///< 0: −12 dB an octave above the reference mode; 1: flat.
	f32 position = 0.3f;    ///< The strike point, 0 to 1: mode n weighted 0.2 + 0.8·|sin π(n + 1)·position|.
};

/// @return @p v held to [0, 1]; NaN takes 0.
[[nodiscard]] inline f32 unit(f32 v) {
	return held(v, 0.f, 1.f);
}

/// @return The voice's settings for @p k: each mode's f/fs (silent at or above 0.49), Q for its T60 (the reference
/// mode's the decay, the higher ones shortened by the material: T60 × ratio^−(0.2 + 2·material)), and gain (the
/// shape's amplitude, tilted by the brightness, weighted by the strike point), the gains summed to kGainTotal times
/// the shape's level.
[[nodiscard]] inline ModalVoiceSettings voice(const Knobs& k) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = Pack<f32, 4>;
	using U = U32Pack<4>;
	const f32 f0 = held(k.frequency, ModalVoice::kLowest, 0.49f);
	const f32 s = unit(k.structure) * static_cast<f32>(kShapes - 1);
	const std::size_t i0 = s < static_cast<f32>(kShapes - 1) ? static_cast<std::size_t>(s) : kShapes - 2;
	const P t{s - static_cast<f32>(i0)};
	const f32* la = kLog2Ratio[i0].data();
	const f32* lb = kLog2Ratio[i0 + 1].data();
	const f32* aa = kAmplitude[i0].data();
	const f32* ab = kAmplitude[i0 + 1].data();
	const P neg_alpha{-(0.2f + (2.f * unit(k.material)))};
	const P neg_tilt{-(2.f * (1.f - unit(k.brightness)))};
	const f32 decay = held(k.decay, 1.f, 1e9f);
	const P q_scale{std::numbers::pi_v<f32> * decay / 6.9077553f}; // Q = π·f·T60 / ln 1000
	const P half_position{0.5f * unit(k.position)};
	const P ceiling{0.49f};
	const P lanes = P::of(0.f, 1.f, 2.f, 3.f);

	std::array<P, kTableModes / 4> gain{};
	std::array<P, kTableModes / 4> freq{};
	std::array<P, kTableModes / 4> q{};
	P sum_gain{0.f};
	U count{0U}; // the sounding modes in each lane: a mask lane is all ones, so count − mask adds one
	for (std::size_t g = 0; g < kTableModes / 4; ++g) {
		const std::size_t n = 4 * g;
		const P lo = P::load(la + n);
		const P l = mul_add(lo, t, P::load(lb + n) - lo);
		const P alo = P::load(aa + n);
		const P a = mul_add(alo, t, P::load(ab + n) - alo);
		const P f = P{f0} * exp2_fast(l);
		const auto sounding = f < ceiling;
		count = count - U{sounding.bits};
		const P mode_q = min(max(q_scale * f * exp2_fast(neg_alpha * l), P{0.5f}), P{ModalVoice::kHighestQ});
		const P weight = P{0.2f} + (P{0.8f} * abs(sine_unit(half_position * (P{static_cast<f32>(n + 1)} + lanes))));
		const P mode_gain = select(sounding, a * exp2_fast(neg_tilt * l) * weight, P{0.f});
		freq[g] = select(sounding, f, ceiling);
		q[g] = select(sounding, mode_q, P{1.f});
		gain[g] = mode_gain;
		sum_gain = sum_gain + mode_gain;
	}
	const f32 total = sum(sum_gain);
	const P norm{total > 0.f ? (kGainTotal * shape_level(k.structure)) / total : 0.f};
	ModalVoiceSettings out{};
	for (std::size_t g = 0; g < kTableModes / 4; ++g) {
		freq[g].store(out.frequency.data() + (4 * g));
		q[g].store(out.q.data() + (4 * g));
		(gain[g] * norm).store(out.gain.data() + (4 * g));
	}
	out.active = count.get(0) + count.get(1) + count.get(2) + count.get(3);
	return out;
}

} // namespace deluge::dsp::fp::modes
