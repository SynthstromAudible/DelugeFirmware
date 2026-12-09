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

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>

/// @file
/// @brief fp::FirString: a Karplus-Strong string whose loop is FIR only, so one voice steps four samples at a time
/// (lanes as time) with plain loads; a view over a line and a state its owner holds (a voice pool slot and lane).
namespace deluge::dsp::fp {

/// @brief A FIR string's state between renders: plain fields, so a voice pool lane can hold it.
struct FirStringState {
	f32 period = 100.f;  ///< The loop's period in samples, where the last render left it.
	f32 last_y = 0.f;    ///< The last loop output, the DC blocker's input.
	f32 last_o = 0.f;    ///< The last blocked output.
	uint32_t write = 0;  ///< The ring's write position.
	uint32_t filled = 0; ///< Samples written since the start, up to the line's length: older taps read as silence.
	f32 pickup = -1.f;   ///< The pickup's position the last render ended at; below 0 before the first.
};

/// @brief y[n] = x[n] + Σ_k c_k·y[n − D0 − k]: a 4-point Catmull-Rom read of the line at the period less one, through
/// a 3-tap damping FIR [b, 1 − 2b, b] (one sample of delay, so the loop's whole delay is the period) times the loop
/// gain, convolved into kTaps taps. With the newest tap D0 ≥ 4 samples old, four outputs need only past samples, so
/// @p Neon steps them as one Pack from kTaps consecutive-sample loads; the scalar form steps one at a time with the
/// same arithmetic in the same order, so the two agree bit for bit (the DC blocker to its rounding).
/// @details The view owns nothing: its owner holds the line (kLineFloats samples, a ring of kLength with its first
/// kMirror mirrored past its end, so any four consecutive samples read contiguously) and the state, and makes a view
/// for each render. **Unwritten memory:** a tap older than the samples written since start() reads as 0, so a line
/// nobody cleared (a slot's last voice) is never heard. The period glides linearly to glide_to's, the taps rebuilt
/// every kGlideRate samples; it is clamped to [6, kLength − 8]. The loop passes DC at full gain, so the output goes
/// through a one-pole DC blocker (pole kDcPole), four a step in closed form.
template <bool Neon>
class FirString {
public:
	static constexpr std::size_t kLength = 2048;                  ///< The ring, a power of two.
	static constexpr std::size_t kMirror = 4;                     ///< Samples mirrored past the ring's end.
	static constexpr std::size_t kLineFloats = kLength + kMirror; ///< The line its owner holds.
	static constexpr std::size_t kTaps = 6;                       ///< A 4-point read convolved with a 3-tap FIR.
	static constexpr std::size_t kGlideRate = 8;                  ///< Samples between a glide's tap rebuilds.
	static constexpr f32 kDcPole = 0.999f;                        ///< The DC blocker's pole: about 7 Hz at 44.1 kHz.

	/// @brief What the owner sets.
	struct Settings {
		f32 frequency = 0.01f;  ///< f/fs.
		f32 feedback = 0.995f;  ///< The loop's gain a pass, [0, 0.9999].
		f32 brightness = 0.25f; ///< The damping FIR's b, [0, 0.25]: 0.25 the darkest.
	};

	/// @brief A view of @p line and @p state at the state's period, with the default tone.
	FirString(std::span<f32, kLineFloats> line, FirStringState& state)
	    : line_{line}, state_{&state}, target_{state.period} {
		set_pitch(state_->period);
	}

	/// @return A string's start at @p frequency: silent, nothing written.
	[[nodiscard]] static FirStringState start(f32 frequency) { return {.period = period_of(frequency)}; }

	/// @brief Takes @p s's tone and sets the pitch to its frequency at once.
	void configure(const Settings& s) {
		state_->period = period_of(s.frequency);
		target_ = state_->period;
		set_tone(s.feedback, s.brightness);
	}
	/// @brief Takes the loop gain @p feedback and the damping @p brightness at the current period (no pitch jump).
	void set_tone(f32 feedback, f32 brightness) {
		feedback_ = std::clamp(feedback, 0.f, 0.9999f);
		brightness_ = std::clamp(brightness, 0.f, 0.25f);
		set_pitch(state_->period);
	}
	/// @brief Puts the pickup at @p position along the string, 0 to 1 (0 and 1, at the ends: off, the output as
	/// without one). The output combs the line with its sample position·period back, as a pickup there hears it.
	void set_pickup(f32 position) { position_ = std::clamp(position, 0.f, 1.f); }
	/// @brief Glides the period linearly to @p frequency's across the next render.
	void glide_to(f32 frequency) { target_ = period_of(frequency); }

	/// @brief @p n samples of @p in into @p out, the output DC-blocked. Neon steps the groups of four and the last
	/// n mod 4 samples one at a time.
	void render(const f32* in, f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const bool gliding = target_ != state_->period;
		const f32 step = gliding ? (target_ - state_->period) / std::ceil(static_cast<f32>(n) / kGlideRate) : 0.f;
		f32 period = state_->period;
		const uint32_t first_write = state_->write;
		const uint32_t first_filled = state_->filled;
		std::size_t i = 0;
		if constexpr (Neon) {
			const std::size_t groups = n & ~std::size_t{3};
			// Glide and the unwritten-memory masking are template arguments: a runtime test in the loop compiles
			// to vcmp + vmrs, which drains the VFP/NEON pipeline every group (~50 cycles on the A9).
			const bool filling = state_->filled < kLength;
			if (gliding) {
				filling ? render_lanes<true, true>(in, out, groups, period, step)
				        : render_lanes<true, false>(in, out, groups, period, step);
			}
			else {
				filling ? render_lanes<false, true>(in, out, groups, period, step)
				        : render_lanes<false, false>(in, out, groups, period, step);
			}
			i = groups;
		}
		render_scalar(in, out, i, n, period, gliding, step);
		state_->period = target_;
		// Off and was off (the ends, or before any position): no call, so the plain string pays only this test
		const auto off = [](f32 p) { return p <= 0.f || p >= 1.f; };
		if (off(position_) && (state_->pickup < 0.f || off(state_->pickup))) {
			state_->pickup = position_;
		}
		else {
			pick_up(out, n, first_write, first_filled);
		}
	}

private:
	using P = Pack<f32, 4>;

	[[nodiscard]] static f32 period_of(f32 frequency) {
		return std::clamp(1.f / std::max(frequency, 1e-6f), 6.f, static_cast<f32>(kLength - 8));
	}

	/// Builds the six taps for @p period in two packs (taps 0–3, then 4–5 and two zeros): the four Catmull-Rom weights
	/// for the read at the period less one (the damping FIR's sample of delay) by Horner, convolved with the damping
	/// FIR times the loop gain as shifted multiply-adds. Both forms build their taps here.
	[[gnu::always_inline]] void set_pitch(f32 period) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		// The clamp again: a glide's accumulated period can round just under 6, which would make the newest tap 3
		// samples old, inside the group being written.
		const f32 read = std::clamp(period, 6.f, static_cast<f32>(kLength - 8)) - 1.f;
		const auto whole = static_cast<std::size_t>(read);
		const P t{read - static_cast<f32>(whole)};
		// Weights for the samples at delays whole − 1 … whole + 2, as cubics in t.
		const P c3 = P::of(-0.5f, 1.5f, -1.5f, 0.5f);
		const P c2 = P::of(1.f, -2.5f, 2.f, -0.5f);
		const P c1 = P::of(-0.5f, 0.f, 0.5f, 0.f);
		const P c0 = P::of(0.f, 1.f, 0.f, 0.f);
		const P w = mul_add(c0, mul_add(c1, mul_add(c2, c3, t), t), t);
		const f32 b = brightness_;
		const f32 g = feedback_;
		const P d0{b * g};
		const P d1{(1.f - (2.f * b)) * g};
		const P d2{b * g};
		lo_ = mul_add(mul_add(w * d0, shift_up<1>(w), d1), shift_up<2>(w), d2);
		hi_ = mul_add(shift_down<3>(w) * d1, shift_down<2>(w), d2);
		newest_ = whole - 1; // ≥ 4: the period's clamp keeps it there
	}

	/// Tap @p K of the six, broadcast from its lane.
	template <std::size_t K>
	[[nodiscard, gnu::always_inline]] P tap() const {
		if constexpr (K < 4) {
			return broadcast<K>(lo_);
		}
		else {
			return broadcast<K - 4>(hi_);
		}
	}

	/// The DC blocker o = y − y₋₁ + R·o₋₁ over one group in closed form: o_l = Σ_m M[l][m]·y_m + P[l]·y₋₁ + Rˡ⁺¹·o₋₁,
	/// with M[l][l] = 1, M[l][m] = (R − 1)·Rˡ⁻ᵐ⁻¹ for m < l, P[l] = −Rˡ.
	struct DcColumns {
		std::array<P, 4> y; ///< Column m: y_m's weight in each lane.
		P last_y;           ///< y₋₁'s weight.
		P last_o;           ///< o₋₁'s weight.
	};
	[[nodiscard]] static DcColumns dc_columns() {
		const f32 r = kDcPole;
		const f32 q = r - 1.f;
		return {.y = {P::of(1.f, q, q * r, (q * r) * r), P::of(0.f, 1.f, q, q * r), P::of(0.f, 0.f, 1.f, q),
		              P::of(0.f, 0.f, 0.f, 1.f)},
		        .last_y = P::of(-1.f, -r, -(r * r), -((r * r) * r)),
		        .last_o = P::of(r, r * r, (r * r) * r, (r * r) * (r * r))};
	}

	/// Four samples a step over [0, @p end): the loop, its four samples into the line, the DC blocker fused (two
	/// accumulators, only o₋₁ carried between groups). Filling: a tap lane older than the samples written reads 0.
	template <bool Gliding, bool Filling>
	void render_lanes(const f32* in, f32* out, std::size_t end, f32& period, f32 step) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kMask = kLength - 1;
		const DcColumns dc = dc_columns();
		P last_y{state_->last_y};
		P last_o{state_->last_o};
		std::size_t write = state_->write;
		[[maybe_unused]] uint32_t filled = state_->filled;
		[[maybe_unused]] const P lanes = P::of(0.f, 1.f, 2.f, 3.f);
		for (std::size_t i = 0; i < end; i += 4) {
			if constexpr (Gliding) {
				if (i % kGlideRate == 0) {
					period = period + step;
					set_pitch(period);
				}
			}
			// Each group, the tap-read and write streams' lines 64 bytes ahead into L1: a voice pool's lines may live
			// in SDRAM, and 16 voices' lines outgrow the L1 (16 voices: refills 4.5 → 1.2 a sample, SDRAM +11.8 % →
			// +5.8 % over SRAM). The L2's own prefetch is already on and its settings don't reach the L1.
			__builtin_prefetch(line_.data() + ((write - newest_ - kTaps + 16) & kMask));
			__builtin_prefetch(line_.data() + ((write + 16) & kMask), 1);
			[[maybe_unused]] const P written = P{static_cast<f32>(filled)} + lanes;
			const auto at = [&](std::size_t k) __attribute__((always_inline)) {
				const P taps = P::load(line_.data() + ((write - newest_ - k) & kMask));
				if constexpr (Filling) {
					// Lane l reads the sample newest + k before its output, which filled + l samples precede: written
					// once filled + l reaches newest + k.
					return select(written >= P{static_cast<f32>(newest_ + k)}, taps, P{0.f});
				}
				else {
					return taps;
				}
			};
			P y = P::load(in + i);
			y = mul_add(y, tap<0>(), at(0));
			y = mul_add(y, tap<1>(), at(1));
			y = mul_add(y, tap<2>(), at(2));
			y = mul_add(y, tap<3>(), at(3));
			y = mul_add(y, tap<4>(), at(4));
			y = mul_add(y, tap<5>(), at(5));
			store(write, y);
			write = (write + 4) & kMask;
			if constexpr (Filling) {
				filled = std::min<uint32_t>(filled + 4, kLength);
			}
			const P a = mul_add(mul_add(dc.y[0] * broadcast<0>(y), dc.y[1], broadcast<1>(y)), dc.y[2], broadcast<2>(y));
			const P b = mul_add(mul_add(dc.y[3] * broadcast<3>(y), dc.last_y, broadcast<3>(last_y)), dc.last_o,
			                    broadcast<3>(last_o));
			last_o = a + b;
			last_o.store(out + i);
			last_y = y;
		}
		state_->write = static_cast<uint32_t>(write);
		if constexpr (Filling) {
			state_->filled = filled;
		}
		if (end > 0) {
			state_->last_y = last_y.get(3);
			state_->last_o = last_o.get(3);
		}
	}

	/// The pickup's per-block values for a position.
	struct Pickup {
		f32 g = 1.f;           ///< The level that holds the fundamental.
		f32 w = 0.f;           ///< The comb's weight in the output: 0 off.
		f32 keep = 1.f;        ///< The plain output's weight.
		f32 near = 1.f;        ///< 1 − frac: the nearer tap's weight.
		f32 frac = 0.f;        ///< The tap's fraction past whole.
		std::size_t whole = 1; ///< The tap's whole samples back.
	};

	/// @return The pickup at @p position on the string of the target period: the tap D = p·P samples back (p folded
	/// to [0, 0.5], D ≥ 1), g = 1 / 2·sin(π·max(D / P, 0.05)) holding the fundamental's level at the tap read (so a
	/// tap clamped to a sample on a top note is not boosted), and the comb faded in over the first 5 % equal-power
	/// (sin and cos of w·π/2: the comb is near a quarter-cycle off the string there, so the level holds).
	[[nodiscard]] Pickup pickup_at(f32 position) const {
		const f32 folded = position <= 0.5f ? position : 1.f - position;
		const f32 w = std::min(1.f, folded / 0.05f);
		if (!(w > 0.f)) {
			return {};
		}
		const f32 d = std::max(1.f, folded * target_);
		const auto whole = static_cast<std::size_t>(d);
		const f32 frac = d - static_cast<f32>(whole);
		const f32 g = 1.f / (2.f * std::sin(std::numbers::pi_v<f32> * std::max(d / target_, 0.05f)));
		const f32 half_pi = std::numbers::pi_v<f32> / 2.f;
		return {.g = g,
		        .w = w < 1.f ? std::sin(w * half_pi) : 1.f,
		        .keep = w < 1.f ? std::cos(w * half_pi) : 0.f,
		        .near = 1.f - frac,
		        .frac = frac,
		        .whole = whole};
	}

	/// The pickup, over the block just written (its first sample at ring position @p first, @p filled written before
	/// it): out = keep·out + w·g·(y − y[−D]), the tap read linearly with unwritten taps as 0. A position changed since
	/// the last render crossfades from the old pickup's output to the new one's across the block (r = (i + 1) / n), so
	/// a moving knob or LFO doesn't step. Every tap is in the past, so Neon steps four at a time.
	void pick_up(f32* out, std::size_t n, uint32_t first, uint32_t filled) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 from_position = state_->pickup < 0.f ? position_ : state_->pickup;
		state_->pickup = position_;
		const Pickup to = pickup_at(position_);
		const bool moving = from_position != position_;
		const Pickup from = moving ? pickup_at(from_position) : to;
		if (!(to.w > 0.f) && !(from.w > 0.f)) {
			return; // off, and was: the output as without a pickup, bit for bit
		}
		const f32 inv_n = 1.f / static_cast<f32>(n);
		std::size_t i = 0;
		if constexpr (Neon) {
			// The masking and the crossfade are template arguments, and the lanes' ages and ramp step as vectors: a
			// scalar moved into the vector unit each group (or a VFP compare) stalls the A9's NEON pipeline.
			const std::size_t groups = n & ~std::size_t{3};
			const bool masking = static_cast<std::size_t>(filled) <= std::max(from.whole, to.whole);
			if (moving) {
				masking ? pick_lanes<true, true>(out, groups, first, filled, from, to, inv_n)
				        : pick_lanes<false, true>(out, groups, first, filled, from, to, inv_n);
			}
			else {
				masking ? pick_lanes<true, false>(out, groups, first, filled, from, to, inv_n)
				        : pick_lanes<false, false>(out, groups, first, filled, from, to, inv_n);
			}
			i = groups;
		}
		constexpr std::size_t kMask = kLength - 1;
		const auto heard = [&](const Pickup& k, std::size_t at, std::size_t age, f32 x) {
			const f32 y = line_[at & kMask];
			const f32 a = age >= k.whole ? line_[(at - k.whole) & kMask] : 0.f;
			const f32 b = age >= k.whole + 1 ? line_[(at - k.whole - 1) & kMask] : 0.f;
			const f32 tap = mul_add(a * k.near, b, k.frac);
			const f32 c = (y - tap) * k.g;
			return mul_add(x * k.keep, c, k.w);
		};
		// Scalar on purpose: each sample gathers its taps at a moving offset (no gather on the A9's NEON)
#pragma clang loop vectorize(disable) interleave(disable)
		for (; i < n; ++i) {
			const std::size_t at = first + i;
			const auto age = static_cast<std::size_t>(filled) + i;
			const f32 o = heard(to, at, age, out[i]);
			if (moving) {
				const f32 r = static_cast<f32>(i + 1) * inv_n;
				const f32 old = heard(from, at, age, out[i]);
				out[i] = mul_add(old, o - old, r);
			}
			else {
				out[i] = o;
			}
		}
	}

	/// One pickup's output over a group: @p x the plain output, @p y the line's samples, @p age the lanes' ages.
	template <bool Masking>
	[[nodiscard, gnu::always_inline]] P heard_lanes(const Pickup& k, const f32* line, std::size_t at, P x, P y,
	                                                [[maybe_unused]] P age) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kMask = kLength - 1;
		P a = P::load(line + ((at - k.whole) & kMask));
		P b = P::load(line + ((at - k.whole - 1) & kMask));
		if constexpr (Masking) {
			a = select(age >= P{static_cast<f32>(k.whole)}, a, P{0.f});
			b = select(age >= P{static_cast<f32>(k.whole + 1)}, b, P{0.f});
		}
		const P tap = mul_add(a * P{k.near}, b, P{k.frac});
		const P c = (y - tap) * P{k.g};
		return mul_add(x * P{k.keep}, c, P{k.w});
	}

	/// The pickup four samples a step over [0, @p end). Masking: a tap older than the samples written reads 0.
	/// Moving: the output crossfades from @p from's to @p to's.
	template <bool Masking, bool Moving>
	void pick_lanes(f32* out, std::size_t end, uint32_t first, uint32_t filled, const Pickup& from, const Pickup& to,
	                f32 inv_n) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kMask = kLength - 1;
		const f32* line = line_.data();
		const P four{4.f};
		// Lane l's sample is filled + l after the first written: its tap k back is written once that reaches k
		[[maybe_unused]] P age = P{static_cast<f32>(filled)} + P::of(0.f, 1.f, 2.f, 3.f);
		[[maybe_unused]] P count = P::of(1.f, 2.f, 3.f, 4.f); // i + 1, the ramp's numerator
		[[maybe_unused]] const P ramp{inv_n};
		for (std::size_t i = 0; i < end; i += 4) {
			const std::size_t at = first + i;
			const P x = P::load(out + i);
			const P y = P::load(line + (at & kMask));
			const P o = heard_lanes<Masking>(to, line, at, x, y, age);
			if constexpr (Moving) {
				const P old = heard_lanes<Masking>(from, line, at, x, y, age);
				mul_add(old, o - old, count * ramp).store(out + i);
				count = count + four;
			}
			else {
				o.store(out + i);
			}
			if constexpr (Masking) {
				age = age + four;
			}
		}
	}

	/// The group's four samples at @p write: one vector store where the ring neither wraps nor needs its mirror.
	[[gnu::always_inline]] void store(std::size_t write, P y) {
		if (write >= kMirror && write + 4 <= kLength) {
			y.store(line_.data() + write);
			return;
		}
		alignas(16) std::array<f32, 4> a{};
		y.store(a.data());
		for (std::size_t l = 0; l < 4; ++l) {
			put(write + l, a[l]);
		}
	}

	/// One sample a step over [@p from, @p end); the taps recomputed at the same four-sample points as the lanes' form.
	void render_scalar(const f32* in, f32* out, std::size_t from, std::size_t end, f32 period, bool gliding, f32 step) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kMask = kLength - 1;
		std::array<f32, kTaps> c{lo_.get(0), lo_.get(1), lo_.get(2), lo_.get(3), hi_.get(0), hi_.get(1)};
		for (std::size_t i = from; i < end; ++i) {
			if (gliding && i % kGlideRate == 0) {
				period = period + step;
				set_pitch(period);
				c = {lo_.get(0), lo_.get(1), lo_.get(2), lo_.get(3), hi_.get(0), hi_.get(1)};
			}
			f32 y = in[i];
			for (std::size_t k = 0; k < kTaps; ++k) {
				const bool written = newest_ + k <= state_->filled;
				y = mul_add(y, c[k], written ? line_[(state_->write - newest_ - k) & kMask] : 0.f);
			}
			put(state_->write, y);
			state_->write = (state_->write + 1) & kMask;
			state_->filled = std::min<uint32_t>(state_->filled + 1, kLength);
			state_->last_o = mul_add(y - state_->last_y, kDcPole, state_->last_o);
			state_->last_y = y;
			out[i] = state_->last_o;
		}
	}

	/// Writes @p y at ring position @p at, and its mirror past the end when it is among the first kMirror.
	void put(std::size_t at, f32 y) {
		const std::size_t i = at & (kLength - 1);
		line_[i] = y;
		if (i < kMirror) {
			line_[kLength + i] = y;
		}
	}

	std::span<f32, kLineFloats> line_;
	FirStringState* state_;
	P lo_{0.f}; ///< Taps 0–3.
	P hi_{0.f}; ///< Taps 4 and 5, then zeros.
	f32 brightness_ = 0.25f;
	f32 feedback_ = 0.995f;
	f32 target_ = 100.f; ///< The period the next render glides to.
	f32 position_ = 0.f; ///< The pickup's position, 0 to 1: 0 and 1 off.
	std::size_t newest_ = 4;
};

} // namespace deluge::dsp::fp
