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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief fp::BowedString: a bowed waveguide string (Smith's, as STK's Bowed) whose loop filters are FIR, so its bow
/// junction, friction included, steps four samples at a time; a view over two lines and a state its owner holds.
namespace deluge::dsp::fp {

/// @brief A bowed string's state, its owner's: where the last render left it.
struct BowedStringState {
	f32 period = 100.f;  ///< The string's period in samples.
	uint32_t write = 0;  ///< The lines' write position.
	uint32_t filled = 0; ///< Samples written since the start, up to a line's length: older taps read as silence.
	f32 velocity = 0.f;  ///< The bow's speed at the last sample.
	f32 contact = 0.f;   ///< The bow's contact at the last sample, 0 (lifted) to 1.
};

/// @brief Two round trips meet at the bow: the nut side's (an inverting reflection, its fractional delay read by
/// Catmull-Rom) and the bridge side's (an inverting, lossy 3-tap damping FIR). Each sample the arrivals sum to the
/// string's velocity v_s at the bow; the bow, at velocity v_b, adds f = contact·Δv·min((|Δv·slope| + 0.75)⁻⁴, 1), with
/// Δv = v_b − v_s and slope 5 − 4·pressure (STK's bow table), plus the input (a strike), to both outgoing waves: the
/// nut side's out is the bridge arrival + f, the bridge side's the nut arrival + f. The output is the bridge arrival.
/// @details **Four samples a step** (@p Neon): every tap of both round trips is at least 4 samples old (the bow held
/// at least 5 samples of round trip from the bridge, the nut side at least 6), so a group's arrivals need only past
/// samples; the scalar form does the same arithmetic in the same order, so the two agree bit for bit. **The owner**
/// holds the lines (two of kLength, each with its first kMirror samples mirrored past its end, so four consecutive
/// samples read contiguously) and the state, and makes a view for each render. **Unwritten memory:** a tap older than
/// the samples written since start() reads as 0, so lines nobody cleared are never heard. **A render** glides the
/// period linearly to glide_to's (the taps rebuilt every kGlideRate samples, the period clamped to [kShortest,
/// kLongest]) and ramps the bow's velocity and contact linearly from the last render's to set_bow's.
template <bool Neon>
class BowedString {
public:
	static constexpr std::size_t kLength = 1024;                   ///< Each line, a power of two.
	static constexpr std::size_t kMirror = 4;                      ///< Samples mirrored past a line's end.
	static constexpr std::size_t kLineFloats = kLength + kMirror;  ///< One line, its mirror included.
	static constexpr std::size_t kLinesFloats = 2 * kLineFloats;   ///< The nut line, then the bridge line.
	static constexpr std::size_t kGlideRate = 8;                   ///< Samples between a glide's tap rebuilds.
	static constexpr f32 kShortest = 12.f;                         ///< The shortest period, in samples.
	static constexpr f32 kLongest = static_cast<f32>(kLength - 8); ///< The longest: about 43 Hz at 44.1 kHz.

	/// @brief A view of @p lines and @p state at the state's period, with no bow and no loss.
	BowedString(std::span<f32, kLinesFloats> lines, BowedStringState& state)
	    : nut_line_{lines.data()}, bridge_line_{lines.data() + kLineFloats}, state_{&state}, target_{state.period},
	      velocity_{state.velocity}, contact_{state.contact} {
		set_pitch(state_->period);
	}

	/// @return A string's start at @p frequency (f/fs): silent, nothing written, the bow lifted.
	[[nodiscard]] static BowedStringState start(f32 frequency) { return {.period = period_of(frequency)}; }

	/// @brief The bridge round trip's gain @p loss and its damping FIR's @p brightness (b, [0, 0.25]).
	void set_tone(f32 loss, f32 brightness) {
		loss_ = held(loss, 0.f, 0.9999f);
		brightness_ = held(brightness, 0.f, 0.25f);
		set_pitch(state_->period);
	}
	/// @brief The bow at @p position (0 to 1 along the string, folded to [0, 0.5] from the bridge), with @p pressure
	/// (0 to 1), and this render's targets for its @p velocity and @p contact (0 lifted to 1), ramped to across it.
	void set_bow(f32 position, f32 pressure, f32 velocity, f32 contact) {
		const f32 p = held(position, 0.f, 1.f);
		position_ = p <= 0.5f ? p : 1.f - p;
		slope_ = 5.f - (4.f * held(pressure, 0.f, 1.f));
		velocity_ = std::isfinite(velocity) ? velocity : 0.f;
		contact_ = held(contact, 0.f, 1.f);
		set_pitch(state_->period);
	}
	/// @brief Glides the period linearly to @p frequency's across the next render.
	void glide_to(f32 frequency) { target_ = period_of(frequency); }

	/// @brief @p n samples into @p out, @p in added to both outgoing waves at the bow. Neon steps the groups of four
	/// and the last n mod 4 samples one at a time.
	void render(const f32* in, f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if (n == 0) {
			return;
		}
		const bool gliding = target_ != state_->period;
		const f32 step = gliding ? (target_ - state_->period) / std::ceil(static_cast<f32>(n) / kGlideRate) : 0.f;
		const f32 inv_n = 1.f / static_cast<f32>(n);
		const Ramp ramp{.velocity = state_->velocity,
		                .velocity_step = (velocity_ - state_->velocity) * inv_n,
		                .contact = state_->contact,
		                .contact_step = (contact_ - state_->contact) * inv_n};
		f32 period = state_->period;
		std::size_t i = 0;
		if constexpr (Neon) {
			const std::size_t groups = n & ~std::size_t{3};
			// Glide and the unwritten-memory masking are template arguments: a runtime test in the loop compiles to
			// vcmp + vmrs, which drains the VFP/NEON pipeline every group on the A9.
			const bool filling = state_->filled < kLength;
			if (gliding) {
				filling ? render_lanes<true, true>(in, out, groups, period, step, ramp)
				        : render_lanes<true, false>(in, out, groups, period, step, ramp);
			}
			else {
				filling ? render_lanes<false, true>(in, out, groups, period, step, ramp)
				        : render_lanes<false, false>(in, out, groups, period, step, ramp);
			}
			i = groups;
		}
		render_scalar(in, out, i, n, period, gliding, step, ramp);
		state_->period = target_;
		state_->velocity = velocity_;
		state_->contact = contact_;
	}

private:
	using P = Pack<f32, 4>;
	static constexpr std::size_t kMask = kLength - 1;

	/// The bow's velocity and contact at sample i: start + step·(i + 1), so the last sample lands on the target.
	struct Ramp {
		f32 velocity;
		f32 velocity_step;
		f32 contact;
		f32 contact_step;
	};

	/// @return @p v held to [@p lo, @p hi]; NaN takes @p lo.
	[[nodiscard]] static f32 held(f32 v, f32 lo, f32 hi) { return std::isnan(v) ? lo : std::clamp(v, lo, hi); }

	[[nodiscard]] static f32 period_of(f32 frequency) {
		return std::clamp(1.f / std::max(held(frequency, 0.f, 1.f), 1e-6f), kShortest, kLongest);
	}

	/// The taps for @p period: the bridge side an integer read at least 4 samples deep through the damping FIR times
	/// the loss (one sample of group delay), the nut side the rest of the period, at least 6, read by Catmull-Rom.
	void set_pitch(f32 period) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 p = std::clamp(period, kShortest, kLongest);
		const auto bridge_read = static_cast<std::size_t>(std::max(std::round((position_ * p) - 1.f), 4.f));
		const f32 b = brightness_;
		const f32 g = loss_;
		bridge_taps_ = {-(b * g), -((1.f - (2.f * b)) * g), -(b * g)};
		bridge_newest_ = bridge_read;
		const f32 nut = std::max(p - static_cast<f32>(bridge_read + 1), 6.f);
		const auto whole = static_cast<std::size_t>(nut);
		const f32 t = nut - static_cast<f32>(whole);
		const f32 t2 = t * t;
		const f32 t3 = t2 * t;
		nut_taps_ = {-(((-t3 + (2.f * t2)) - t) * 0.5f), -((((3.f * t3) - (5.f * t2)) + 2.f) * 0.5f),
		             -((((-3.f * t3) + (4.f * t2)) + t) * 0.5f), -((t3 - t2) * 0.5f)};
		nut_newest_ = whole - 1; // ≥ 5: the nut side's floor of 6
	}

	/// STK's bow table on Δv: Δv·min((|Δv·slope| + 0.75)⁻⁴, 1), as squares and one reciprocal (no table, no lane read).
	template <class V>
	[[nodiscard, gnu::always_inline]] static V friction(V dv, V slope) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::abs;
		using dsp::min;
		using dsp::reciprocal;
		const V a = abs(dv * slope) + V{0.75f};
		const V a2 = a * a;
		return dv * min(reciprocal(a2 * a2), V{1.f});
	}

	/// Four samples a step over [0, @p end): both arrivals, the junction, both lines written. Filling: a tap lane
	/// older than the samples written reads 0.
	template <bool Gliding, bool Filling>
	void render_lanes(const f32* in, f32* out, std::size_t end, f32& period, f32 step, const Ramp& ramp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		std::size_t write = state_->write;
		[[maybe_unused]] uint32_t filled = state_->filled;
		[[maybe_unused]] const P lanes = P::of(0.f, 1.f, 2.f, 3.f);
		const P four{4.f};
		P count = P::of(1.f, 2.f, 3.f, 4.f); // i + 1, the ramps' numerator, stepped as a vector
		const P velocity{ramp.velocity};
		const P velocity_step{ramp.velocity_step};
		const P contact{ramp.contact};
		const P contact_step{ramp.contact_step};
		const P slope{slope_};
		for (std::size_t i = 0; i < end; i += 4) {
			if constexpr (Gliding) {
				if (i % kGlideRate == 0) {
					period = period + step;
					set_pitch(period);
				}
			}
			[[maybe_unused]] const P written = P{static_cast<f32>(filled)} + lanes;
			const auto tap = [&](const f32* line, std::size_t newest, std::size_t k) __attribute__((always_inline)) {
				const P taps = P::load(line + ((write - newest - k) & kMask));
				if constexpr (Filling) {
					// Lane l reads the sample newest + k before its output, which filled + l samples precede
					return select(written >= P{static_cast<f32>(newest + k)}, taps, P{0.f});
				}
				else {
					return taps;
				}
			};
			P nut{0.f};
			for (std::size_t k = 0; k < 4; ++k) {
				nut = mul_add(nut, P{nut_taps_[k]}, tap(nut_line_, nut_newest_, k));
			}
			P bridge{0.f};
			for (std::size_t k = 0; k < 3; ++k) {
				bridge = mul_add(bridge, P{bridge_taps_[k]}, tap(bridge_line_, bridge_newest_, k));
			}
			const P bow = mul_add(velocity, velocity_step, count);
			const P touch = mul_add(contact, contact_step, count);
			const P f = mul_add(P::load(in + i), touch, friction(bow - (nut + bridge), slope));
			bridge.store(out + i);
			store(nut_line_, write, bridge + f);
			store(bridge_line_, write, nut + f);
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
	void render_scalar(const f32* in, f32* out, std::size_t from, std::size_t end, f32 period, bool gliding, f32 step,
	                   const Ramp& ramp) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		for (std::size_t i = from; i < end; ++i) {
			if (gliding && i % kGlideRate == 0) {
				period = period + step;
				set_pitch(period);
			}
			const uint32_t filled = state_->filled;
			const std::size_t write = state_->write;
			f32 nut = 0.f;
			for (std::size_t k = 0; k < 4; ++k) {
				const bool written = nut_newest_ + k <= filled;
				nut = mul_add(nut, nut_taps_[k], written ? nut_line_[(write - nut_newest_ - k) & kMask] : 0.f);
			}
			f32 bridge = 0.f;
			for (std::size_t k = 0; k < 3; ++k) {
				const bool written = bridge_newest_ + k <= filled;
				bridge = mul_add(bridge, bridge_taps_[k],
				                 written ? bridge_line_[(write - bridge_newest_ - k) & kMask] : 0.f);
			}
			const auto count = static_cast<f32>(i + 1);
			const f32 bow = mul_add(ramp.velocity, ramp.velocity_step, count);
			const f32 touch = mul_add(ramp.contact, ramp.contact_step, count);
			const f32 f = mul_add(in[i], touch, friction(bow - (nut + bridge), slope_));
			out[i] = bridge;
			put(nut_line_, write, bridge + f);
			put(bridge_line_, write, nut + f);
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

	f32* nut_line_;
	f32* bridge_line_;
	BowedStringState* state_;
	std::array<f32, 4> nut_taps_{};
	std::array<f32, 3> bridge_taps_{};
	std::size_t nut_newest_ = 5;
	std::size_t bridge_newest_ = 4;
	f32 target_ = 100.f;     ///< The period the next render glides to.
	f32 position_ = 0.12f;   ///< The bow's distance from the bridge, a fraction of the string, [0, 0.5].
	f32 slope_ = 3.f;        ///< The friction curve's: 5 − 4·pressure.
	f32 velocity_ = 0.f;     ///< The bow's velocity this render ramps to.
	f32 contact_ = 0.f;      ///< The bow's contact this render ramps to.
	f32 loss_ = 0.f;         ///< The bridge round trip's gain.
	f32 brightness_ = 0.25f; ///< The bridge damping FIR's b.
};

} // namespace deluge::dsp::fp
