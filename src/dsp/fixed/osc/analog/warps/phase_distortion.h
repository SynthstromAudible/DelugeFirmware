/*
 * Copyright © 2026 Mark Adams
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

#include "dsp/core/neon_estimates.h"
#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/models.h"
#include "dsp/fixed/osc/analog/part.h"
#include "dsp/fixed/osc/analog/warp.h"
#include <argon.hpp>
#include <array>
#include <cstdint>

namespace deluge::dsp::fixed::analog {

/// Phase distortion (vaguely casio like? idk I didn't look very hard) its oscillator read at a smooth function of its
/// phase, which hurries through part of the cycle and lingers over the rest but never runs backwards.
/// This is purposeful to avoid needing complicated anti aliasing.
/// Strongly consider before changing that!
///
/// The function is two steps, one inside the other. With x the oscillator's phase and all phases in cycles:
///
///   h = x + L · lean(x)                    the lean: one half of the cycle takes longer than the other
///   f = h + (a / r) · (step(r · h) − r · h)     the bends: r of them a cycle
///
/// - lean(x) is a smooth odd wave, one a cycle, near enough a sine: two parabolas, u (1 − |u|), u = 2x. They meet at
/// the same slope, in the middle and across the wrap, so the phase's speed carries on through both.
/// - step(θ) goes from −½ to ½ over each cycle of θ, all of it within the middle 1/g: half of 2gθ's smooth step
///   v (15 − 10v² + 3v⁴) / 8, whose first two derivatives are 0 where it's held, at v = ±1. So nothing has a corner.
/// - Each step only ever rises, so for a up to 1 and |L| up to kLean so does f. Its slope, what the oscillator's pitch
///   is multiplied by at that moment, is up to 15g/8 (times the lean's, up to 1.84) in the bend and 1 − a out of it.
///
/// What each of its controls is:
/// - Ratio is r, the bends a cycle. They're the warper's own phase, at that ratio of its oscillator's pitch, so between
///   whole numbers they drift through the cycle rather than jump, and sweeping it doesn't click. The voice starts it in
///   step with the oscillator (bendsInStep()), so at whole numbers the bends are always in the same place, unless the
///   modulator's detuned, its retrigger phase is off or the ratio moves during the note.
/// - Colour is the amount: a, and it scales the lean too. At 0 the oscillator's left as it is.
/// - Shape is how sharp the bends are: g from 1, the whole cycle one long bend, to 8.
/// - Timbre is the symmetry: the lean's size and which way. 0 is none. It changes the balance of the harmonics: at even
///   ratios a sine has no even ones without it.
///
/// A saw's and a sine's lean has its still points at the wave's zero crossings, so it gives neither any DC. (Bends
/// moved by the retrigger phase can.) There, though, it would leave a square as it is, whose edges are all a warp can
/// move, so a square's is a quarter of a cycle on and makes one half longer: a pulse width, with that pulse's DC. Whole
/// bends don't move a plain square's edges either.
///
/// High notes: a bend that's over in a few samples aliases, so its sharpness is held to what the pitch leaves room for
/// (kSamplesPerBend, kSamplesPerCycle), and past the gentlest its amount falls as the inverse square of the pitch.
///
/// The offsets, f − x, are what an FM warper's sine is to its oscillator, so the oscillator reads and band limits them
/// the same way (StoredOffsets, RecordedOffsets).
struct PhaseDistortionWarp {
	/// The most the bends' amount goes to. Short of 1, where the phase would stop between bends: a square whose edge
	/// was there would chatter, the phase rounding either side of it
	static constexpr float kMaxAmount = 0.94f;
	/// The lean's most, in cycles for each unit of u (1 − |u|). Its slope there is from −1 to 1 in u, so from −2
	/// to 2 in x: at 0.42 h's slope is never below 0.16
	static constexpr float kLean = 0.42f;
	/// The sharpest bend's g is 1 / (1 − this)² = 8
	static constexpr float kSharpness = 0.6464466f; // 1 − 1/√8
	/// The fewest samples a bend may take, and the fewest a whole cycle at the bend's top speed may
	static constexpr float kSamplesPerBend = 8.f;
	static constexpr float kSamplesPerCycle = 8.f;
	/// The slope of a bend at its middle for g = 1: the step's, 15/8
	static constexpr float kSteepest = 15.f / 8.f;
	/// Below this many bends a cycle they get no deeper: their offset goes as 1 / r
	static constexpr float kFewestBends = 0.25f;
	/// The most bends a cycle: the ratio setting's highest, and all the loop has room for with the lean
	static constexpr float kMaxRatio = 32.f;

	/// The bends' increment: a ratio of its oscillator's (@p pitch). Past the sample rate it wraps, where the other
	/// warpers drop an octave (ratio_increment()): the bends have all but faded out up there, and this way they're
	/// still in step with the oscillator when the pitch comes back down
	static uint32_t increment(uint32_t pitch, const BlockParams::Ramp& ratio) {
		const Argon<uint32_t> bends = Argon<float>{ratio.start}.Min(Argon<float>{kMaxRatio}).ConvertTo<uint32_t, 24>();
		ArgonHalf<uint32_t> kept = // (not const: GetLane() needs it so)
		    ArgonHalf<uint32_t>{pitch}.MultiplyLong(bends.GetLow()).ShiftRightNarrow<24>();
		return kept.GetLane<0>();
	}

	/// Whether it does nothing all block
	static bool is_off(const BlockParams& params) { return params.colour.is_zero(); }

	/// The offsets from its oscillator's own ramp (@p phase before the block, at @p pitch) over an @p n sample block,
	/// into @p offsets (room for n rounded up to 16), the bends' phase in the warper's state moved on
	/// @param per_n 1 / @p n
	static void render(const WarperSetup& warper, Model model, uint32_t phase, uint32_t pitch, int32_t n, float per_n,
	                   uint32_t* offsets) {
		// Most sounds have no lean, and it's over a third of the work
		if (warper.params.timbre.is_zero()) {
			render_offsets<false>(warper, phase, pitch, n, per_n, offsets);
		}
		else {
			render_offsets<true>(warper, model == Model::SQUARE ? phase + (1u << 30) : phase, pitch, n, per_n, offsets);
		}
	}

	/// The bends' phase in @p state moved on @p n samples
	static void advance(UnitState& state, uint32_t bend_increment, int32_t n) {
		state.phase += bend_increment * static_cast<uint32_t>(n);
		state.read_phase = state.phase;
		state.held = 0.f; // it has no sound of its own
	}

private:
	/// A ramp in 32 bits, to @p kBits fractional bits, from @p ends' lanes 0 and 1, the start's last @p kZeros bits 0
	template <int kBits, int kZeros = 0>
	[[gnu::always_inline]] static StreamedRamp<int32_t> fixed_ramp(Argon<float> ends, float per_n) {
		const Argon<float> start{ends.GetLane<0>()};
		const Argon<float> per_sample = (Argon<float>{ends.GetLane<1>()} - start) * per_n;
		const Argon<int32_t> from = start.template ConvertTo<int32_t, kBits>() & Argon<int32_t>{-(1 << kZeros)};
		return {from, per_sample.template ConvertTo<int32_t, kBits>()};
	}

	/// The lean's level, in cycles and in the bends' own (r times that), stepped every 16 samples rather than ramped:
	/// a 14 bit and an 11 bit fraction in the top halves of core registers. Steps an eighth of a block's change, where
	/// an oscillator's own controls step by all of it
	class Stairs {
	public:
		Stairs() = default;
		[[gnu::always_inline]] Stairs(Argon<float> cycles, Argon<float> bends, float per_n) {
			const Argon<float> starts = cycles.ZipWith(bends)[0]; // (cycles' start, bends', their ends)
			const Argon<float> last{starts.GetHigh(), starts.GetHigh()};
			const Argon<float> first{starts.GetLow(), starts.GetLow()};
			const Argon<float> per_pass = (last - first) * Argon<float>{16.f * per_n}.Min(Argon<float>{1.f});
			const Argon<float> scale{0x1p30f, 0x1p27f, 0x1p30f, 0x1p27f};
			const Argon<float> from = first.MultiplyAdd(per_pass, 0.5f); // the first 16's middle
			alignas(16) std::array<int32_t, 4> values;
			(Argon<float>{from.GetLow(), per_pass.GetLow()} * scale).ConvertTo<int32_t>().StoreTo(values.data());
			cycles_ = values[0] + (1 << 15); // their tops are taken: rounded, not down
			bends_ = values[1] + (1 << 15);
			cycles_step_ = values[2];
			bends_step_ = values[3];
		}
		[[gnu::always_inline]] Argon<int16_t> in_cycles() const {
			return splat_here(static_cast<int16_t>(cycles_ >> 16));
		}
		[[gnu::always_inline]] Argon<int16_t> in_bends() const {
			return splat_here(static_cast<int16_t>(bends_ >> 16));
		}
		[[gnu::always_inline]] void next() {
			cycles_ += cycles_step_;
			bends_ += bends_step_;
		}

	private:
		int32_t cycles_ = 0;
		int32_t bends_ = 0;
		int32_t cycles_step_ = 0;
		int32_t bends_step_ = 0;
	};

	/// 16 samples, side by side so that neither 8 waits on its own chain of steps (as Pair's two 4s)
	using Two = Pair<Argon<int16_t>>;

	/// The tops of 16 32 bit values, rounded
	[[gnu::always_inline]] static Two tops(Vec8<int32_t> x, Vec8<int32_t> y) {
		return {{x.a.ShiftRightRoundNarrow<16>(), x.b.ShiftRightRoundNarrow<16>()},
		        {y.a.ShiftRightRoundNarrow<16>(), y.b.ShiftRightRoundNarrow<16>()}};
	}
	/// The tops of 16 phases, rounded down: rounded to nearest, the last of a cycle would wrap
	[[gnu::always_inline]] static Two tops_down(Vec8<int32_t> x, Vec8<int32_t> y) {
		return {{x.a.ShiftRightNarrow<16>(), x.b.ShiftRightNarrow<16>()},
		        {y.a.ShiftRightNarrow<16>(), y.b.ShiftRightNarrow<16>()}};
	}
	/// u (1 − |u|). (−1's magnitude wraps, and what's taken away saturates: it comes to 2^-15, near enough its 0)
	[[gnu::always_inline]] static Two lean_at(Two u) {
		// These signed lanes wrap on purpose, at −1.
		// TODO: We know they're technically undefined because of int wrapping not being defined.
		return u - u.MultiplyRoundFixedQMax(Two{u.a.Absolute(), u.b.Absolute()});
	}
	/// v (15 − 10v² + 3v⁴) / 8, as v + v (½w + ⅜w²), w = 1 − v²: every part of it below 1
	[[gnu::always_inline]] static Two step_at(Two v, Argon<int16_t> one) {
		const Two w = Two{one, one} - v.MultiplyRoundFixedQMax(v);
		const Two w_squared = w.MultiplyRoundFixedQMax(w);
		const Two three_quarters{w_squared.a - w_squared.a.ShiftRight<2>(), w_squared.b - w_squared.b.ShiftRight<2>()};
		const Two rise{w.a.AddHalve(three_quarters.a), w.b.AddHalve(three_quarters.b)};
		const Two more = v.MultiplyRoundFixedQMax(rise);
		return {v.a.AddSaturate(more.a), v.b.AddSaturate(more.b)};
	}
	/// The products of 8 pairs of 16 bit values, in 32
	[[gnu::always_inline]] static Vec8<int32_t> products(Argon<int16_t> x, Argon<int16_t> y) {
		return {x.GetLow().MultiplyLong(y.GetLow()), x.GetHigh().MultiplyLong(y.GetHigh())};
	}

	/// The loop. The phases are in 32 bits throughout, so that f never runs backwards by a rounding; the lean's and the
	/// step's curves are worked out in 16, 8 samples to a vector. That leaves f within about 2^-15 of a cycle, or 2^-11
	/// where a sharp bend magnifies the lean's rounding. A ratio well below 1 magnifies all of it, as a / r.
	///
	/// A phase as a signed 32 bit value is half cycles, Q31, or cycles, Q32. The offsets are summed at an eighth of
	/// that, which has room for a / r (up to 4) and the lean
	///
	/// Returns "offsets" in place. An offset is the difference between the raw and bent phase at sample k
	///
	/// Honestly I know the math up top is correct and I'm hoping this accurately implements it. praise be to claude.
	template <bool kLeaning>
	[[gnu::noinline]] static void render_offsets(const WarperSetup& warper, uint32_t phase, uint32_t pitch, int32_t n,
	                                             float per_n, uint32_t* offsets) {
		UnitState& state = *warper.state;
		const uint32_t bend_increment = increment(pitch, warper.ratio);
		const Ends ends = work_out(warper, pitch);
		// Its start to the 12 bits the step's multiplied by: θ's then multiplied by just the same, so they meet exactly
		// where the bends' phase wraps
		StreamedRamp<int32_t> amounts = fixed_ramp<28, 16>(ends.amount, per_n);
		StreamedRamp<int32_t> sharpnesses = fixed_ramp<28>(ends.sharpness, per_n); // an eighth of g, Q31
		Stairs lean_levels;
		if constexpr (kLeaning) {
			lean_levels = Stairs{ends.lean, ends.lean * ends.ratio, per_n};
		}
		StreamedRamp<int32_t> cycle{Argon<uint32_t>{phase}.As<int32_t>(), Argon<uint32_t>{pitch}.As<int32_t>()};
		StreamedRamp<int32_t> bends{Argon<uint32_t>{state.phase}.As<int32_t>(),
		                            Argon<uint32_t>{bend_increment}.As<int32_t>()};
		const Argon<int16_t> one{int16_t{0x7FFF}};

		for (int32_t i = 0; i < n; i += 16) {
			Vec8<int32_t> theta0 = bends.next();
			Vec8<int32_t> theta1 = bends.next();
			Two lean{int16_t{0}};
			if constexpr (kLeaning) {
				const Vec8<int32_t> cycle0 = cycle.next(); // (named: arguments are made in any order)
				const Vec8<int32_t> cycle1 = cycle.next();
				lean = lean_at(tops_down(cycle0, cycle1));
				const Argon<int16_t> in_bends = lean_levels.in_bends();
				// These signed lanes wrap on purpose: θ is a phase.
				// TODO: We know they're technically undefined because of int wrapping not being defined.
				theta0 = theta0 + products(lean.a, in_bends).template ShiftLeft<6>();
				theta1 = theta1 + products(lean.b, in_bends).template ShiftLeft<6>();
			}
			// v = g θ, held to ±1 as it's narrowed: the shift is 3 short of 16, which is the eighth put back
			const Vec8<int32_t> eighth0 = theta0.MultiplyRoundFixedQMax(sharpnesses.next());
			const Vec8<int32_t> eighth1 = theta1.MultiplyRoundFixedQMax(sharpnesses.next());
			const Two step = step_at(
			    {{eighth0.a.ShiftRightRoundSaturateNarrow<13>(), eighth0.b.ShiftRightRoundSaturateNarrow<13>()},
			     {eighth1.a.ShiftRightRoundSaturateNarrow<13>(), eighth1.b.ShiftRightRoundSaturateNarrow<13>()}},
			    one);
			// The lean, plus a / r times the step less θ
			const Vec8<int32_t> amount0 = amounts.next();
			const Vec8<int32_t> amount1 = amounts.next();
			const Two level = tops(amount0, amount1);
			Vec8<int32_t> offset0 = doubled_products(step.a, level.a);
			Vec8<int32_t> offset1 = doubled_products(step.b, level.b);
			if constexpr (kLeaning) {
				const Argon<int16_t> in_cycles = lean_levels.in_cycles();
				offset0 = add_products(offset0, lean.a, in_cycles);
				offset1 = add_products(offset1, lean.b, in_cycles);
				lean_levels.next();
			}
			offset0 = offset0 - theta0.MultiplyRoundFixedQMax(amount0);
			offset1 = offset1 - theta1.MultiplyRoundFixedQMax(amount1);
			offset0.template ShiftLeft<3>().template As<uint32_t>().StoreTo(offsets + i);
			offset1.template ShiftLeft<3>().template As<uint32_t>().StoreTo(offsets + i + 8);
		}
		advance(state, bend_increment, n);
	}

	/// @p sum plus products()
	[[gnu::always_inline]] static Vec8<int32_t> add_products(Vec8<int32_t> sum, Argon<int16_t> x, Argon<int16_t> y) {
		return {sum.a.MultiplyAddLong(x.GetLow(), y.GetLow()), sum.b.MultiplyAddLong(x.GetHigh(), y.GetHigh())};
	}
	/// Twice products()
	[[gnu::always_inline]] static Vec8<int32_t> doubled_products(Argon<int16_t> x, Argon<int16_t> y) {
		return {x.GetLow().MultiplyDoubleSaturateLong(y.GetLow()), x.GetHigh().MultiplyDoubleSaturateLong(y.GetHigh())};
	}

	/// What the loop ramps across the block: each one's start and end in lanes 0 and 1
	struct Ends {
		Argon<float> amount;    ///< a / r
		Argon<float> lean;      ///< L
		Argon<float> ratio;     ///< r
		Argon<float> sharpness; ///< g
	};

	/// As vectors throughout: a float compare waits on the VFP's flags (vmrs), which holds the A9 up
	[[gnu::always_inline]] static Ends work_out(const WarperSetup& warper, uint32_t pitch) {
		const auto both = [](const BlockParams::Ramp& ramp) {
			const ArgonHalf<float> half = ArgonHalf<float>::Load(&ramp.start);
			return Argon<float>{half, half};
		};
		const Argon<float> one{1.f};
		const Argon<float> ratio = both(warper.ratio).Max(Argon<float>{0.f}).Min(Argon<float>{kMaxRatio});
		const Argon<float> amount = both(warper.params.colour).Absolute().Min(one);
		const Argon<float> symmetry = both(warper.params.timbre).Min(one).Max(Argon<float>{-1.f});
		const Argon<float> gentle = one - (both(warper.params.shape).Absolute().Min(one) * kSharpness);
		// The share of a cycle the pitch wants each bend to take, where the lean's at its fastest: past 1 there isn't
		// room for one
		const Argon<float> lean = (amount * symmetry) * kLean;
		const Argon<float> fastest = one.MultiplyAdd(lean.Absolute(), Argon<float>{2.f});
		const Argon<float> per_sample = Argon<uint32_t>{pitch}.ConvertTo<float, 32>() * fastest;
		const Argon<float> wanted =
		    per_sample * (ratio * kSamplesPerBend).Max(Argon<float>{kSamplesPerCycle * kSteepest});
		const Argon<float> room = neon::reciprocal<1>(wanted.Max(one));
		const Argon<float> width = (gentle * gentle).Max(wanted.Min(one));
		return {.amount = (((amount * room) * room) * kMaxAmount)
		                  * neon::reciprocal<1>(ratio.Max(Argon<float>{kFewestBends})),
		        .lean = lean,
		        .ratio = ratio,
		        .sharpness = neon::reciprocal<1>(width)};
	}
};

} // namespace deluge::dsp::fixed::analog
