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
#include "dsp/float/osc/u32_pack.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief Exciters for the resonators (a noise burst, a mallet, particles and an open-loop bow), each four samples a
/// step with lanes as time (@p Neon, the last n mod 4 one at a time), beside its plain per-sample form. Each is a view
/// over a state of plain fields its owner holds (a voice pool lane), made afresh for each render.
namespace deluge::dsp::fp::exciter {

/// @brief Numerical Recipes' 32-bit LCG, x ← A·x + C, as one stream: scalar a step at a time, or four consecutive
/// values a step (four serial steps, then one int-to-float convert of all four), the same sequence exactly.
struct Lcg {
	static constexpr uint32_t kA = 1664525U;
	static constexpr uint32_t kC = 1013904223U;

	uint32_t x = 22222U;

	/// The next value, in [−1, 1).
	[[nodiscard]] f32 next() {
		x = (kA * x) + kC;
		return to_unit(x);
	}
	/// The next four values, lane l the l-th; the stream moves on by four.
	[[nodiscard]] Pack<f32, 4> next4() {
		const uint32_t a = (kA * x) + kC;
		const uint32_t b = (kA * a) + kC;
		const uint32_t c = (kA * b) + kC;
		const uint32_t d = (kA * c) + kC;
		x = d;
		// Each value's top 24 bits are below 2^24, so the int32 conversion is exact, as the scalar's.
		const Pack<f32, 4> top = from_int_bits(U32Pack<4>::of(a, b, c, d) >> 8);
		return (top * Pack<f32, 4>{2.f / 16777216.f}) - Pack<f32, 4>{1.f};
	}
	[[nodiscard]] static f32 to_unit(uint32_t v) { return (static_cast<f32>(v >> 8U) * (2.f / 16777216.f)) - 1.f; }
};

/// @brief A noise burst's state.
struct NoiseBurstState {
	uint32_t noise = 22222U; ///< The noise stream's LCG.
	f32 level = 0.f;         ///< The next sample's level.
	f32 step = 1.f;          ///< The level's factor a sample.
};

/// @brief White noise times an exponential decay from a trigger's level: falls 60 dB in @p decay samples.
template <bool Neon>
class NoiseBurst {
public:
	using State = NoiseBurstState;
	explicit NoiseBurst(State& state) : s_{&state} {}

	void trigger(f32 level, f32 decay) {
		s_->level = level;
		s_->step = std::pow(10.f, -3.f / std::max(decay, 1.f));
	}
	/// The level under which the burst has ended (−140 dB): it renders silence and draws no more noise.
	static constexpr f32 kEnded = 1e-7f;

	void render(f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if (s_->level < kEnded) {
			s_->level = 0.f;
			std::fill_n(out, n, 0.f);
			return;
		}
		Lcg noise{.x = s_->noise};
		std::size_t i = 0;
		if constexpr (Neon) {
			using P = Pack<f32, 4>;
			const std::size_t groups = n & ~std::size_t{3};
			if (groups > 0) {
				const f32 step = s_->step;
				const f32 s2 = step * step;
				const P stride{s2 * s2};
				P level = P{s_->level} * P::of(1.f, step, s2, s2 * step);
				for (; i < groups; i += 4) {
					(noise.next4() * level).store(out + i);
					level = level * stride;
				}
				s_->level = level.get(0);
			}
		}
		for (; i < n; ++i) {
			out[i] = noise.next() * s_->level;
			s_->level = s_->level * s_->step;
		}
		s_->noise = noise.x;
	}

private:
	State* s_;
};

/// @brief A mallet's state.
struct MalletState {
	f32 level = 0.f;     ///< 16 times the strike's peak.
	f32 inv_width = 0.f; ///< 1/W.
	f32 phase = 2.f;     ///< The next sample's x; past 1 the strike has ended.
	uint32_t left = 0;   ///< Samples of strike still to render: four a step stops on it, with no float test.
};

/// @brief A smooth strike W samples wide (a harder mallet is a shorter one): the quartic bump 16x²(1 − x)² at x = n/W
/// for n < W (Hann-like: peak 1, flat at both ends, area 8W/15), four multiplies where a raised cosine needs a sine.
/// The strike's end stops the work.
template <bool Neon>
class Mallet {
public:
	using State = MalletState;
	explicit Mallet(State& state) : s_{&state} {}

	void trigger(f32 level, f32 width) {
		const f32 w = std::max(width, 2.f);
		s_->inv_width = 1.f / w;
		s_->level = 16.f * level;
		s_->phase = 0.f;
		s_->left = static_cast<uint32_t>(std::ceil(w));
	}
	void render(f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		std::size_t i = 0;
		if constexpr (Neon) {
			using P = Pack<f32, 4>;
			const std::size_t groups = n & ~std::size_t{3};
			const P level{s_->level};
			const P stride{4.f * s_->inv_width};
			P phase = P{s_->phase} + (P::of(0.f, 1.f, 2.f, 3.f) * P{s_->inv_width});
			std::size_t g = 0;
			for (; g < groups && s_->left > 0; g += 4) {
				const P bump = phase * (P{1.f} - phase);
				const P pulse = (bump * bump) * level;
				select(phase < P{1.f}, pulse, P{0.f}).store(out + g);
				phase = phase + stride;
				s_->left = s_->left > 4 ? s_->left - 4 : 0;
			}
			for (; g < groups; g += 4) {
				P{0.f}.store(out + g);
			}
			if (groups > 0) {
				s_->phase = std::min(phase.get(0), 2.f);
			}
			i = groups;
		}
		for (; i < n; ++i) {
			const f32 bump = s_->phase * (1.f - s_->phase);
			out[i] = s_->phase < 1.f ? (bump * bump) * s_->level : 0.f;
			s_->phase = std::min(s_->phase + s_->inv_width, 2.f);
			s_->left = s_->left > 0 ? s_->left - 1 : 0;
		}
	}

private:
	State* s_;
};

/// @brief Particles' state.
struct ParticlesState {
	uint32_t chance = 1U;   ///< The draws' LCG.
	uint32_t height = 777U; ///< The heights' LCG.
	f32 threshold = -1.f;   ///< A draw below it fires: 2·density − 1.
	f32 level = 1.f;        ///< The impulses' scale.
};

/// @brief Dust: an impulse of random height on each sample with probability @p density.
template <bool Neon>
class Particles {
public:
	using State = ParticlesState;
	explicit Particles(State& state) : s_{&state} {}

	void configure(f32 density, f32 level) {
		s_->threshold = (2.f * density) - 1.f; // a uniform draw in [−1, 1) falls below it with probability density
		s_->level = level;
	}
	void render(f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		Lcg chance{.x = s_->chance};
		Lcg height{.x = s_->height};
		std::size_t i = 0;
		if constexpr (Neon) {
			using P = Pack<f32, 4>;
			const std::size_t groups = n & ~std::size_t{3};
			const P threshold{s_->threshold};
			const P level{s_->level};
			for (; i < groups; i += 4) {
				const P draw = chance.next4();
				const P h = height.next4();
				select(draw < threshold, h * level, P{0.f}).store(out + i);
			}
		}
		for (; i < n; ++i) {
			const f32 draw = chance.next();
			const f32 h = height.next();
			out[i] = draw < s_->threshold ? h * s_->level : 0.f;
		}
		s_->chance = chance.x;
		s_->height = height.x;
	}

private:
	State* s_;
};

/// @brief An open-loop bow's state.
struct SynthBowState {
	uint32_t noise = 4242U;  ///< The friction noise's LCG.
	f32 increment = 0.0025f; ///< The period's phase a sample.
	f32 stick = 0.88f;       ///< The share of a period it sticks: 1 − β.
	f32 up = 0.1f;           ///< The sticking velocity.
	f32 down = -0.7f;        ///< The slipping velocity.
	f32 noise_level = 0.f;   ///< The friction noise while slipping.
	f32 phase = 0.f;         ///< The next sample's phase in [0, 1).
};

/// @brief An open-loop bow: the ideal Helmholtz velocity at the bow (sticking at +v for 1 − β of each period,
/// slipping at −v(1 − β)/β for β, zero mean) plus noise times @p pressure while it slips. A cheap bowed drive for any
/// resonator; no stick-slip feedback.
template <bool Neon>
class SynthBow {
public:
	using State = SynthBowState;
	explicit SynthBow(State& state) : s_{&state} {}

	void configure(f32 frequency, f32 position, f32 velocity, f32 pressure) {
		s_->increment = frequency;
		s_->stick = 1.f - std::clamp(position, 0.02f, 0.5f);
		s_->up = velocity;
		s_->down = -velocity * (s_->stick / (1.f - s_->stick));
		s_->noise_level = pressure * velocity;
	}
	void render(f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		Lcg noise{.x = s_->noise};
		std::size_t i = 0;
		if constexpr (Neon) {
			using P = Pack<f32, 4>;
			const std::size_t groups = n & ~std::size_t{3};
			if (groups > 0) {
				const f32 inc = s_->increment;
				const P start = P{s_->phase} + P::of(0.f, inc, 2.f * inc, 3.f * inc);
				P phase = start - trunc_nonnegative(start);
				const P stride{4.f * inc};
				const P stick{s_->stick};
				const P up{s_->up};
				const P down{s_->down};
				const P noise_level{s_->noise_level};
				for (; i < groups; i += 4) {
					const P slip = down + (noise.next4() * noise_level);
					select(phase < stick, up, slip).store(out + i);
					phase = phase + stride;
					phase = phase - trunc_nonnegative(phase);
				}
				s_->phase = phase.get(0);
			}
		}
		for (; i < n; ++i) {
			const f32 r = noise.next();
			out[i] = s_->phase < s_->stick ? s_->up : s_->down + (r * s_->noise_level);
			const f32 next = s_->phase + s_->increment;
			s_->phase = next - std::floor(next);
		}
		s_->noise = noise.x;
	}

private:
	State* s_;
};

} // namespace deluge::dsp::fp::exciter
