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
#include "dsp/float/physical/mode_tables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>

/// @file
/// @brief fp::Fdn: a pitched four-line feedback delay network (a body: a box, a tank or a plate ringing), its lines'
/// lanes as time so one voice steps four samples at a time; a view over four lines and a state its owner holds.
namespace deluge::dsp::fp {

/// @brief A body's state, its owner's: where the last render left it.
struct FdnState {
	f32 period = 100.f;                               ///< The shortest line's length in samples: the note's period.
	uint32_t write = 0;                               ///< The lines' write position.
	uint32_t filled = 0;                              ///< Samples written since the start, up to a line's length.
	f32 structure = 0.f;                              ///< The lines' ratios' spread, 0 (all the period) to 1.
	f32 cosine = 1.f;                                 ///< The mix's rotation.
	f32 sine = 0.f;                                   ///<
	std::array<f32, 4> in{0.5f, 0.5f, 0.5f, 0.5f};    ///< The strike's gain into each line.
	std::array<f32, 4> out{0.5f, -0.5f, 0.5f, -0.5f}; ///< Each line's gain into the output.
};

/// @brief Four delay lines at the note's period times ratios 2^(structure·k), k = {0, 0.364, 0.668, 0.936} (the
/// spike's 1 : 1.287 : 1.589 : 1.913 at structure 1, every line the period at 0). Each line is read by Catmull-Rom at
/// its length less one through a 3-tap damping FIR times its gain (60 dB down in the decay at its own length), six
/// taps; the four outputs mix through two butterfly stages, each a rotation by θ = character·π/4 (orthogonal at every
/// θ: four combs at 0, fully diffuse at 1), and go back into the lines with the input times each line's in-gain; the
/// output is the outputs times their out-gains. In- and out-gains come from the position, each set of unit power.
/// @details **Four samples a step** (@p Neon): every line is at least 7 samples, so every tap is at least 4 samples
/// old and a group's outputs load from consecutive samples; the scalar form does the same arithmetic in the same order
/// (one network for both), so they agree bit for bit. **The owner** holds the lines (four of kLength, each with its
/// first kMirror samples mirrored past its end) and the state, and makes a view for each render. **Unwritten
/// memory:** a tap older than the samples written since start() reads as 0. **A render** glides the period and the
/// structure linearly to their targets (the taps rebuilt every kGlideRate samples; the period clamped so the longest
/// line fits), and ramps the mix's rotation and the tap gains linearly from the last render's to this one's.
template <bool Neon>
class Fdn {
public:
	static constexpr std::size_t kLength = 1024;                      ///< Each line, a power of two.
	static constexpr std::size_t kMirror = 4;                         ///< Samples mirrored past a line's end.
	static constexpr std::size_t kLines = 4;                          ///< The network's lines.
	static constexpr std::size_t kLineFloats = kLength + kMirror;     ///< One line, its mirror included.
	static constexpr std::size_t kLinesFloats = kLines * kLineFloats; ///< The four lines, back to back.
	static constexpr std::size_t kTaps = 6;                           ///< A line's read taps.
	static constexpr std::size_t kGlideRate = 8;                      ///< Samples between a glide's tap rebuilds.
	static constexpr f32 kShortest = 7.f;                             ///< The shortest line, in samples.
	static constexpr f32 kLongest = static_cast<f32>(kLength - 8);    ///< The longest line, in samples.
	/// log₂ of each line's ratio to the period at structure 1.
	static constexpr std::array<f32, kLines> kSpread{0.f, 0.364f, 0.668f, 0.936f};

	/// @brief A view of @p lines and @p state, at the state's period, structure, rotation and taps.
	Fdn(std::span<f32, kLinesFloats> lines, FdnState& state)
	    : lines_{lines.data()}, state_{&state}, structure_{state.structure}, cosine_{state.cosine}, sine_{state.sine},
	      in_{state.in}, out_{state.out} {
		set_pitch(state_->period, state_->structure);
	}

	/// @return A body's start at @p frequency (f/fs) with the shape given: silent, nothing written.
	[[nodiscard]] static FdnState start(f32 frequency, f32 structure, f32 character, f32 position) {
		FdnState s{};
		s.structure = held(structure, 0.f, 1.f);
		s.period = period_of(frequency, s.structure);
		rotation(character, s.cosine, s.sine);
		taps(position, s.in, s.out);
		return s;
	}

	/// @brief Each line falls 60 dB in @p decay samples at its own length; @p brightness is the damping FIR's b, [0,
	/// 0.25].
	void set_tone(f32 decay, f32 brightness) {
		decay_ = held(decay, 1.f, std::numeric_limits<f32>::max());
		brightness_ = held(brightness, 0.f, 0.25f);
		set_pitch(state_->period, state_->structure);
	}
	/// @brief This render's targets: the lines' ratios' @p structure, the mix's density @p character and the taps'
	/// @p position, each 0 to 1.
	void set_shape(f32 structure, f32 character, f32 position) {
		structure_ = held(structure, 0.f, 1.f);
		rotation(character, cosine_, sine_);
		taps(position, in_, out_);
	}
	/// @brief Glides the period to @p frequency's across the next render.
	void glide_to(f32 frequency) {
		frequency_ = frequency;
		gliding_to_ = true;
	}

	/// @brief @p n samples of @p in into @p out. Neon steps the groups of four and the last n mod 4 one at a time.
	void render(const f32* in, f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if (n == 0) {
			return;
		}
		const f32 target = gliding_to_ ? period_of(frequency_, structure_) : fitted(state_->period, structure_);
		const bool gliding = target != state_->period || structure_ != state_->structure;
		const f32 steps = std::ceil(static_cast<f32>(n) / kGlideRate);
		const Glide glide{.period = gliding ? (target - state_->period) / steps : 0.f,
		                  .structure = gliding ? (structure_ - state_->structure) / steps : 0.f};
		const f32 inv_n = 1.f / static_cast<f32>(n);
		Ramp ramp{.cosine = state_->cosine,
		          .cosine_step = (cosine_ - state_->cosine) * inv_n,
		          .sine = state_->sine,
		          .sine_step = (sine_ - state_->sine) * inv_n};
		for (std::size_t l = 0; l < kLines; ++l) {
			ramp.in[l] = state_->in[l];
			ramp.in_step[l] = (in_[l] - state_->in[l]) * inv_n;
			ramp.out[l] = state_->out[l];
			ramp.out_step[l] = (out_[l] - state_->out[l]) * inv_n;
		}
		f32 period = state_->period;
		f32 structure = state_->structure;
		std::size_t i = 0;
		if constexpr (Neon) {
			const std::size_t groups = n & ~std::size_t{3};
			// Glide and the masking are template arguments: a runtime test in the loop drains the A9's pipeline
			const bool filling = state_->filled < kLength;
			if (gliding) {
				filling ? render_lanes<true, true>(in, out, groups, period, structure, glide, ramp)
				        : render_lanes<true, false>(in, out, groups, period, structure, glide, ramp);
			}
			else {
				filling ? render_lanes<false, true>(in, out, groups, period, structure, glide, ramp)
				        : render_lanes<false, false>(in, out, groups, period, structure, glide, ramp);
			}
			i = groups;
		}
		render_scalar(in, out, i, n, period, structure, gliding, glide, ramp);
		state_->period = target;
		state_->structure = structure_;
		state_->cosine = cosine_;
		state_->sine = sine_;
		state_->in = in_;
		state_->out = out_;
	}

private:
	using P = Pack<f32, 4>;
	static constexpr std::size_t kMask = kLength - 1;

	/// A glide's steps, every kGlideRate samples.
	struct Glide {
		f32 period;
		f32 structure;
	};
	/// The rotation and the taps at sample i: start + step·(i + 1), so the last sample lands on the targets.
	struct Ramp {
		f32 cosine{};
		f32 cosine_step{};
		f32 sine{};
		f32 sine_step{};
		std::array<f32, kLines> in{};
		std::array<f32, kLines> in_step{};
		std::array<f32, kLines> out{};
		std::array<f32, kLines> out_step{};
	};

	/// @return @p v held to [@p lo, @p hi]; NaN takes @p lo.
	[[nodiscard]] static f32 held(f32 v, f32 lo, f32 hi) { return std::isnan(v) ? lo : std::clamp(v, lo, hi); }

	/// @return The longest line's ratio at @p structure.
	[[nodiscard]] static f32 longest_ratio(f32 structure) { return std::exp2(structure * kSpread[kLines - 1]); }
	/// @return @p period clamped so every line fits at @p structure.
	[[nodiscard]] static f32 fitted(f32 period, f32 structure) {
		return std::clamp(period, kShortest, kLongest / longest_ratio(structure));
	}
	[[nodiscard]] static f32 period_of(f32 frequency, f32 structure) {
		return fitted(1.f / std::max(held(frequency, 0.f, 1.f), 1e-6f), structure);
	}

	/// The mix's rotation for @p character: θ = character·π/4.
	static void rotation(f32 character, f32& cosine, f32& sine) {
		const f32 theta = held(character, 0.f, 1.f) * (std::numbers::pi_v<f32> / 4.f);
		cosine = std::cos(theta);
		sine = std::sin(theta);
	}
	/// The taps for @p position: into line l cos(π·p·(l + ½)), out of it (−1)ˡ·sin(π·(1 − p)·(l + ½)), each set of
	/// unit power (an even ½ each where a set vanishes).
	static void taps(f32 position, std::array<f32, kLines>& in, std::array<f32, kLines>& out) {
		const f32 p = held(position, 0.f, 1.f);
		const f32 pi = std::numbers::pi_v<f32>;
		f32 in_power = 0.f;
		f32 out_power = 0.f;
		for (std::size_t l = 0; l < kLines; ++l) {
			const f32 at = static_cast<f32>(l) + 0.5f;
			in[l] = std::cos(pi * p * at);
			out[l] = (l % 2 == 0 ? 1.f : -1.f) * std::sin(pi * (1.f - p) * at);
			in_power = in_power + (in[l] * in[l]);
			out_power = out_power + (out[l] * out[l]);
		}
		// Where a set vanishes, an even ½ each (the strike in phase, the output alternating, as the spike's)
		const auto normalise = [](std::array<f32, kLines>& g, f32 power, const std::array<f32, kLines>& even) {
			if (power < 1e-6f) {
				g = even;
				return;
			}
			const f32 scale = 1.f / std::sqrt(power);
			for (f32& v : g) {
				v = v * scale;
			}
		};
		normalise(in, in_power, {0.5f, 0.5f, 0.5f, 0.5f});
		normalise(out, out_power, {0.5f, -0.5f, 0.5f, -0.5f});
	}

	/// Every line's taps for @p period and @p structure: the Catmull-Rom read at its length less one convolved with the
	/// damping FIR times its gain.
	void set_pitch(f32 period, f32 structure) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr f32 kLog2Of1000 = 9.965784f; // 3·log2(10)
		// The four lines' ratios and gains a pack at a time through a fast exp2 (no libm): a glide rebuilds the taps
		// every kGlideRate samples, and eight library exp2 calls a rebuild cost the gliding voice ~150 cycles a sample
		using dsp::fp::modes::exp2_fast;
		const f32 s = held(structure, 0.f, 1.f);
		const P ratios = exp2_fast(P{s} * P::of(kSpread[0], kSpread[1], kSpread[2], kSpread[3]));
		const f32 p = std::clamp(period, kShortest, kLongest / ratios.get(kLines - 1));
		const P lengths = min(max(P{p} * ratios, P{kShortest}), P{kLongest});
		const P gains = exp2_fast(lengths * P{-kLog2Of1000 / decay_});
		alignas(16) std::array<f32, kLines> length_of{};
		alignas(16) std::array<f32, kLines> gain_of{};
		lengths.store(length_of.data());
		gains.store(gain_of.data());
		const f32 b = brightness_;
		for (std::size_t l = 0; l < kLines; ++l) {
			const f32 length = length_of[l];
			const f32 gain = gain_of[l];
			const f32 read = length - 1.f;
			const auto whole = static_cast<std::size_t>(read);
			const f32 t = read - static_cast<f32>(whole);
			const f32 t2 = t * t;
			const f32 t3 = t2 * t;
			const std::array<f32, 4> w{((-t3 + (2.f * t2)) - t) * 0.5f, (((3.f * t3) - (5.f * t2)) + 2.f) * 0.5f,
			                           (((-3.f * t3) + (4.f * t2)) + t) * 0.5f, (t3 - t2) * 0.5f};
			const std::array<f32, 3> damp{b * gain, (1.f - (2.f * b)) * gain, b * gain};
			taps_[l] = {};
			for (std::size_t j = 0; j < 4; ++j) {
				for (std::size_t d = 0; d < 3; ++d) {
					taps_[l][j + d] = taps_[l][j + d] + (w[j] * damp[d]);
				}
			}
			newest_[l] = whole - 1; // ≥ 5: every line at least kShortest
		}
	}

	/// The network after the lines' reads @p o: the two rotation stages, each line's feedback (@p back) with the input
	/// @p x at its in-gain, and the output @p y. One form for the lanes and the scalar loop, so they agree.
	template <class V>
	[[gnu::always_inline]] static void network(const std::array<V, kLines>& o, V cosine, V sine, V x,
	                                           const std::array<V, kLines>& in, const std::array<V, kLines>& out,
	                                           std::array<V, kLines>& back, V& y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V a0 = (cosine * o[0]) + (sine * o[1]);
		const V a1 = (cosine * o[1]) - (sine * o[0]);
		const V a2 = (cosine * o[2]) + (sine * o[3]);
		const V a3 = (cosine * o[3]) - (sine * o[2]);
		const std::array<V, kLines> b{(cosine * a0) + (sine * a2), (cosine * a1) + (sine * a3),
		                              (cosine * a2) - (sine * a0), (cosine * a3) - (sine * a1)};
		y = out[0] * o[0];
		for (std::size_t l = 0; l < kLines; ++l) {
			back[l] = mul_add(b[l], in[l], x);
			if (l > 0) {
				y = mul_add(y, out[l], o[l]);
			}
		}
	}

	/// Four samples a step over [0, @p end). Filling: a tap lane older than the samples written reads 0.
	template <bool Gliding, bool Filling>
	void render_lanes(const f32* in, f32* out, std::size_t end, f32& period, f32& structure, const Glide& glide,
	                  const Ramp& ramp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		std::size_t write = state_->write;
		[[maybe_unused]] uint32_t filled = state_->filled;
		[[maybe_unused]] const P lanes = P::of(0.f, 1.f, 2.f, 3.f);
		const P four{4.f};
		P count = P::of(1.f, 2.f, 3.f, 4.f); // i + 1, the ramps' numerator, stepped as a vector
		for (std::size_t i = 0; i < end; i += 4) {
			if constexpr (Gliding) {
				if (i % kGlideRate == 0) {
					period = period + glide.period;
					structure = structure + glide.structure;
					set_pitch(period, structure);
				}
			}
			[[maybe_unused]] const P written = P{static_cast<f32>(filled)} + lanes;
			std::array<P, kLines> o{};
			for (std::size_t l = 0; l < kLines; ++l) {
				const f32* line = lines_ + (l * kLineFloats);
				P y{0.f};
				for (std::size_t k = 0; k < kTaps; ++k) {
					P tap = P::load(line + ((write - newest_[l] - k) & kMask));
					if constexpr (Filling) {
						tap = select(written >= P{static_cast<f32>(newest_[l] + k)}, tap, P{0.f});
					}
					y = mul_add(y, P{taps_[l][k]}, tap);
				}
				o[l] = y;
			}
			std::array<P, kLines> gin{};
			std::array<P, kLines> gout{};
			for (std::size_t l = 0; l < kLines; ++l) {
				gin[l] = mul_add(P{ramp.in[l]}, P{ramp.in_step[l]}, count);
				gout[l] = mul_add(P{ramp.out[l]}, P{ramp.out_step[l]}, count);
			}
			const P cosine = mul_add(P{ramp.cosine}, P{ramp.cosine_step}, count);
			const P sine = mul_add(P{ramp.sine}, P{ramp.sine_step}, count);
			std::array<P, kLines> back{};
			P y{0.f};
			network(o, cosine, sine, P::load(in + i), gin, gout, back, y);
			y.store(out + i);
			for (std::size_t l = 0; l < kLines; ++l) {
				store(lines_ + (l * kLineFloats), write, back[l]);
			}
			write = (write + 4) & kMask;
			count = count + four;
			if constexpr (Filling) {
				filled = std::min<uint32_t>(filled + 4, kLength);
			}
		}
		state_->write = static_cast<uint32_t>(write);
		if constexpr (Filling) {
			state_->filled = filled;
		}
	}

	/// One sample a step over [@p from, @p end), the taps rebuilt at the same four-sample points as the lanes' form.
	void render_scalar(const f32* in, f32* out, std::size_t from, std::size_t end, f32 period, f32 structure,
	                   bool gliding, const Glide& glide, const Ramp& ramp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t i = from; i < end; ++i) {
			if (gliding && i % kGlideRate == 0) {
				period = period + glide.period;
				structure = structure + glide.structure;
				set_pitch(period, structure);
			}
			const uint32_t filled = state_->filled;
			const std::size_t write = state_->write;
			std::array<f32, kLines> o{};
			for (std::size_t l = 0; l < kLines; ++l) {
				const f32* line = lines_ + (l * kLineFloats);
				f32 y = 0.f;
				for (std::size_t k = 0; k < kTaps; ++k) {
					const bool written = newest_[l] + k <= filled;
					y = mul_add(y, taps_[l][k], written ? line[(write - newest_[l] - k) & kMask] : 0.f);
				}
				o[l] = y;
			}
			const auto count = static_cast<f32>(i + 1);
			std::array<f32, kLines> gin{};
			std::array<f32, kLines> gout{};
			for (std::size_t l = 0; l < kLines; ++l) {
				gin[l] = mul_add(ramp.in[l], ramp.in_step[l], count);
				gout[l] = mul_add(ramp.out[l], ramp.out_step[l], count);
			}
			const f32 cosine = mul_add(ramp.cosine, ramp.cosine_step, count);
			const f32 sine = mul_add(ramp.sine, ramp.sine_step, count);
			std::array<f32, kLines> back{};
			f32 y = 0.f;
			network(o, cosine, sine, in[i], gin, gout, back, y);
			out[i] = y;
			for (std::size_t l = 0; l < kLines; ++l) {
				put(lines_ + (l * kLineFloats), write, back[l]);
			}
			state_->write = static_cast<uint32_t>((write + 1) & kMask);
			state_->filled = std::min<uint32_t>(filled + 1, kLength);
		}
	}

	/// The group's four samples at @p write into @p line: one vector store where the ring neither wraps nor needs its
	/// mirror.
	[[gnu::always_inline]] static void store(f32* line, std::size_t write, P y) {
		if (write >= kMirror && write + 4 <= kLength) {
			y.store(line + write);
			return;
		}
		alignas(16) std::array<f32, 4> a{};
		y.store(a.data());
		for (std::size_t l = 0; l < 4; ++l) {
			put(line, write + l, a[l]);
		}
	}

	/// Writes @p y at ring position @p at of @p line, and its mirror past the end when it is among the first kMirror.
	static void put(f32* line, std::size_t at, f32 y) {
		const std::size_t i = at & kMask;
		line[i] = y;
		if (i < kMirror) {
			line[kLength + i] = y;
		}
	}

	f32* lines_;
	FdnState* state_;
	std::array<std::array<f32, kTaps>, kLines> taps_{};
	std::array<std::size_t, kLines> newest_{};
	f32 decay_ = std::numeric_limits<f32>::max(); ///< Samples to fall 60 dB.
	f32 brightness_ = 0.25f;                      ///< The damping FIR's b.
	f32 frequency_ = 0.f;                         ///< glide_to's frequency, when set.
	bool gliding_to_ = false;                     ///< glide_to was called this render.
	f32 structure_;                               ///< This render's targets.
	f32 cosine_;
	f32 sine_;
	std::array<f32, kLines> in_;
	std::array<f32, kLines> out_;
};

} // namespace deluge::dsp::fp
