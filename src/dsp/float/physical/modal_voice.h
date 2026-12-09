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
#include "dsp/float/math/detail.h"
#include "dsp/float/math/sine.h"
#include "dsp/float/physical/modal_resonator.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief fp::ModalVoice: one voice's 16 modes, each a rotating complex one-pole (the coupled form) four to a vector,
/// a view over state its owner holds (a voice pool slot's line), mono.
namespace deluge::dsp::fp {

inline constexpr std::size_t kModalModes = 16; ///< A modal voice's modes: four groups of four.

/// @brief What a modal voice rings for a block: each mode's f/fs, quality and gain, and how many sound.
struct ModalVoiceSettings {
	std::array<f32, kModalModes> frequency{}; ///< f/fs, clamped to [1/48000, 0.49]; NaN takes the lower bound.
	std::array<f32, kModalModes> q{};         ///< Clamped to [0.5, 1e7]; NaN takes 0.5.
	std::array<f32, kModalModes> gain{};      ///< Clamped to [−4, 4]; NaN takes 0.
	uint32_t active = 0;                      ///< Modes 0 … active − 1 sound, the rest are at rest.
};

/// @brief A modal voice's state, its owner's: trivially copyable, zero at rest (so a zeroed region is a silent voice).
struct alignas(16) ModalVoiceState {
	std::array<f32, kModalModes> re{};        ///< Each mode's complex state, real part.
	std::array<f32, kModalModes> im{};        ///< Its imaginary part, the output.
	std::array<f32, kModalModes> gain{};      ///< Each mode's gain as it ramps, times its peak scale.
	std::array<f32, kModalModes> a{};         ///< Each mode's pole, r·cos θ, as the last block left it.
	std::array<f32, kModalModes> b{};         ///< r·sin θ.
	std::array<f32, kModalModes> radius{};    ///< r, for the next glide.
	std::array<f32, kModalModes> frequency{}; ///< The last block's f/fs, for the next glide.
	uint32_t started = 0;                     ///< 0: the next block takes its poles at once.
};

/// @brief M = 16 modes, each a complex one-pole s ← p·s + x on the trapezoidal SVF band-pass's own pole
/// p = r·e^(iθ), its output Im(s) scaled by 2Q(1 − r) so a mode peaks at Q at its centre and rings and decays as the
/// SVF's does. A block renders one group of four modes at a time over the whole block (two at once spill and run
/// 25–33 % slower on the A9), into an accumulator its caller lends, then sums the lanes.
/// @details **Per block** each mode's pole is worked out once: a fast tangent, reciprocals and square roots, no sine
/// or cosine. **A glide** (TermChange::GLIDE, once started) turns each pole by a fixed complex step a sample, so its
/// radius moves geometrically and its angle linearly from the last block's pole to this one's, landing on it; a
/// ringing mode keeps its energy through the move. **Gains** ramp linearly per sample; a mode at rest takes its target
/// at once. Modes from `active` on are put to rest.
class ModalVoice {
	using V = Pack<f32, 4>;
	static constexpr std::size_t kGroups = kModalModes / 4;

public:
	static constexpr std::size_t kMaxBlock = 128; ///< The longest block, and the accumulator's length.
	static constexpr f32 kLowest = 1.f / 48000.f;
	static constexpr f32 kHighest = 0.49f;
	static constexpr f32 kHighestQ = 1e7f;
	static constexpr f32 kLargestGain = 4.f;

	/// @brief A view of @p state.
	explicit ModalVoice(ModalVoiceState& state) : s_{&state} {}

	/// @brief Takes @p settings for the next block, the poles reaching them as @p change says (at once before the
	/// voice has started).
	void configure(const ModalVoiceSettings& settings, TermChange change) {
		for (std::size_t i = 0; i < kModalModes; ++i) {
			// Each comparison fails on NaN, which so takes the lower bound (0 for a gain)
			const f32 f = settings.frequency[i];
			const f32 q = settings.q[i];
			const f32 g = settings.gain[i];
			frequency_[i] = std::min(f >= kLowest ? f : kLowest, kHighest);
			q_[i] = std::min(q >= 0.5f ? q : 0.5f, kHighestQ);
			gain_[i] = std::isnan(g) ? 0.f : std::clamp(g, -kLargestGain, kLargestGain);
		}
		active_ = std::min<std::size_t>(settings.active, kModalModes);
		glide_ = change == TermChange::GLIDE && s_->started != 0;
	}

	/// @brief @p n samples (at most kMaxBlock) of @p in rung into @p out, through @p acc (n packs of scratch).
	void render(const f32* in, f32* out, std::size_t n, V* acc) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		assert(n <= kMaxBlock);
		std::fill_n(acc, n, V{0.f});
		const std::size_t groups = (active_ + 3) / 4;
		for (std::size_t g = 0; g < groups; ++g) {
			glide_ ? group<true>(g, in, n, acc) : group<false>(g, in, n, acc);
		}
		for (std::size_t g = groups; g < kGroups; ++g) {
			rest(g);
		}
		for (std::size_t t = 0; t < n; ++t) {
			out[t] = sum(acc[t]);
		}
		s_->frequency = frequency_;
		s_->started = 1;
	}

private:
	/// The pole the trapezoidal SVF band-pass has at frequency @p f and quality @p q: with g = tan(π·f), k = 1/q,
	/// c0 = 1 + g(g + k), a = r·cos θ = (1 − g²)/c0, r² = 1 − 2gk/c0 (1 − r² kept exact however near 1 r is) and
	/// b = r·sin θ = g·√(4 − k²)/c0; the peak scale is 2Q(1 − r).
	[[gnu::always_inline]] static void pole(V f, V q, V& a, V& b, V& radius, V& scale) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V g = detail::fast_tan_pi(f);
		const V k = reciprocal(q);
		const V inv_c0 = reciprocal(V{1.f} + (g * (g + k)));
		a = (V{1.f} - (g * g)) * inv_c0;
		const V one_less_r2 = ((g * k) * V{2.f}) * inv_c0;
		const V r2 = V{1.f} - one_less_r2;
		// r² − a² = g²(4 − k²)/c0², exactly: the difference itself cancels to a float's precision for a low mode (a
		// 20 Hz mode 8–15 cents sharp), so b = g·√(4 − k²)/c0
		const V four_less_k2 = max(V{4.f} - (k * k), V{0.f});
		b = (g * (four_less_k2 * rsqrt(max(four_less_k2, V{1e-30f})))) * inv_c0;
		radius = r2 * rsqrt(max(r2, V{1e-30f}));
		scale = (q * V{2.f}) * (one_less_r2 * reciprocal(V{1.f} + radius)); // 1 − r = (1 − r²)/(1 + r)
	}

	/// Group @p g's four modes over the block.
	template <bool Glide>
	[[gnu::always_inline]] void group(std::size_t g, const f32* in, std::size_t n, V* acc) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::size_t at = 4 * g;
		const V freq = V::load(frequency_.data() + at);
		V a1{};
		V b1{};
		V r1{};
		V scale{};
		pole(freq, V::load(q_.data() + at), a1, b1, r1, scale);
		V re = V::load(s_->re.data() + at);
		V im = V::load(s_->im.data() + at);
		const auto at_rest = select(abs(re) <= V{0.f}, abs(im), V{1.f}) <= V{0.f};
		const V target = V::load(gain_.data() + at) * scale;
		V gain = select(at_rest, target, V::load(s_->gain.data() + at));
		const V step = (target - gain) * V{1.f / static_cast<f32>(n)};
		bool moving = false;
		if constexpr (Glide) {
			// Only a group whose pitch moves audibly (over 0.1 %, 1.7 cents, in a block) turns its poles sample by
			// sample: the coupled form keeps a mode's energy when its pole jumps, and a step's magnitude, a hair off
			// its target in float, compounds through the block into extra decay. A held note's vibrato, or a moving
			// decay, material or Q, takes the plain loop at its new pole.
			const V drift = abs(freq - V::load(s_->frequency.data() + at)) - (freq * V{1e-3f});
			moving = sum(max(drift, V{0.f})) > 0.f;
		}
		if (moving) {
			// The step q = ρ·e^(iΔ) a sample: the radius geometric, the angle linear, from the last pole to this one
			// A lane at rest (never rendered, or rested since) has no last pole to turn from: it starts at its new pole
			// and stays there, the step 1
			const V inv{1.f / static_cast<f32>(n)};
			const V last_radius = select(at_rest, r1, V::load(s_->radius.data() + at));
			const V rho = V{1.f} + (((r1 * reciprocal(max(last_radius, V{1e-30f}))) - V{1.f}) * inv);
			const V turn = select(at_rest, V{0.f}, (freq - V::load(s_->frequency.data() + at)) * inv);
			// The step's angle from the polynomial sine and cosine, its magnitude made ρ exactly: their magnitude is a
			// hair off 1, which compounded through a block shortened every modulated note's decay (1.6–3.2 dB/s)
			const V sa = sine_unit(turn + V{0.25f});
			const V sb = sine_unit(turn);
			const V unit = rsqrt(max((sa * sa) + (sb * sb), V{1e-30f}));
			const V qa = select(at_rest, V{1.f}, rho * (sa * unit));
			const V qb = select(at_rest, V{0.f}, rho * (sb * unit));
			V a = select(at_rest, a1, V::load(s_->a.data() + at));
			V b = select(at_rest, b1, V::load(s_->b.data() + at));
			for (std::size_t t = 0; t < n; ++t) {
				const V na = (a * qa) - (b * qb);
				b = (a * qb) + (b * qa);
				a = na;
				const V x{in[t]};
				const V nre = ((a * re) - (b * im)) + x;
				im = (b * re) + (a * im);
				re = nre;
				gain = gain + step;
				acc[t] = mul_add(acc[t], gain, im);
			}
		}
		else {
			for (std::size_t t = 0; t < n; ++t) {
				const V x{in[t]};
				const V nre = ((a1 * re) - (b1 * im)) + x;
				im = (b1 * re) + (a1 * im);
				re = nre;
				gain = gain + step;
				acc[t] = mul_add(acc[t], gain, im);
			}
		}
		// The exact new pole: a glide's rotations land on it, to rounding
		a1.store(s_->a.data() + at);
		b1.store(s_->b.data() + at);
		r1.store(s_->radius.data() + at);
		re.store(s_->re.data() + at);
		im.store(s_->im.data() + at);
		gain.store(s_->gain.data() + at);
	}

	/// Group @p g put to rest.
	void rest(std::size_t g) {
		const std::size_t at = 4 * g;
		for (std::size_t l = 0; l < 4; ++l) {
			s_->re[at + l] = 0.f;
			s_->im[at + l] = 0.f;
			s_->gain[at + l] = 0.f;
		}
	}

	ModalVoiceState* s_;
	alignas(16) std::array<f32, kModalModes> frequency_{};
	alignas(16) std::array<f32, kModalModes> q_{};
	alignas(16) std::array<f32, kModalModes> gain_{};
	std::size_t active_ = 0;
	bool glide_ = false;
};

} // namespace deluge::dsp::fp
