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

#include "dsp/core/neon_estimates.h"
#include "dsp/fixed/osc/analog/core.h"
#include "dsp/fixed/osc/analog/state.h"
#include "util/fixedpoint.h"

#include <algorithm>
#include <argon.hpp>
#include <array>
#include <bit>
#include <cstdint>
#include <type_traits>

/// @file
/// @brief The driver: renders any oscillator core, read wherever a phase source says, band limited.
///
/// It is the only code that knows about both the cores and what warps them. A unit's block is:
///  1. **One pass** (stream_unit()): the core's evaluate() over lanes of its read phase, 8 samples at a time. The
///     read phase is the unit's own ramp, made in registers, moved to where its phase source says: an FM warper's
///     offsets added, a sync's restarts taken off. Each vector of samples goes straight to whatever takes them: an
///     oscillator's, at its gain, into the output (render_unit_into()); a warper's sine into the block its oscillator
///     then reads.
///  2. **Band limiting**, as corrections to what that pass wrote, a couple for every time the read phase crosses one
///     of the core's edges:
///     - on a ramp, by stepping from edge to edge: it costs per edge, so next to nothing for low notes;
///     - under FM by testing every step, 8 at a time (band_limit_recorded()). A step is signed, so FM that runs the
///       phase backwards still finds its edges;
///     - at a sync's restart, sized by the core where it restarted less where it had got to, and for each edge
///       crossed in the restart's step, before or after the restart, at its own place.
///
/// **One sample late.** A crossing's correction also lands on the sample before it, which at a block's first sample
/// is the previous block's last. So every unit holds its last sample back until the next block: a block's output is
/// the held sample and its own first n − 1. A crossing is always handled in the block holding the sample after it.
namespace deluge::dsp::fixed::analog {

/// A unit's level in an output, ramped across a block: sample k at start + (k + 1) · per_sample
struct OutputGain {
	float start;
	float per_sample;

	/// From where a block's level starts and ends, with @p per_n 1 / the block's length
	static OutputGain from(BlockParams::Ramp ramp, float per_n) {
		return {.start = ramp.start, .per_sample = (ramp.end - ramp.start) * per_n};
	}
	/// Samples 0 to 3's levels; add 4 · per_sample for each vector after
	[[nodiscard]] Argon<float> lanes() const {
		return Argon<float>{start}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, per_sample);
	}
	/// Sample @p k's level
	[[nodiscard]] float at(int32_t k) const { return start + (per_sample * static_cast<float>(k + 1)); }
};

namespace driver_internal {

/// Where a unit's band limiting corrections go: into the output its samples went to (render_unit_into()), where each
/// landed, one sample late, at that sample's level. They're sparse, a couple a crossing
struct Corrections {
	int32_t* out; ///< The block's output, Q31
	int32_t n;    ///< Its length
	OutputGain gain;
	const float* multipliers; ///< Null, or what each output sample was multiplied by on top of its gain (Multiplied)
	float held;               ///< The sample held for the next block: corrections to the block's last sample go here

	/// @p value onto the unit's sample @p sample of the block (−1 is the one held from the last block)
	[[gnu::always_inline]] void add(int32_t sample, float value) {
		const int32_t at = sample + 1; // where it went out
		if (at >= n) {
			held += value; // not out yet
			return;
		}
		float level = gain.at(at);
		if (multipliers != nullptr) {
			level *= multipliers[at];
		}
		out[at] += static_cast<int32_t>(value * level);
	}

	/// The polyBLEP for a jump of @p jump (after − before) between sample @p before and the next, the later of them
	/// @p t of a sample past it.
	///
	/// The two samples it lands on are side by side in the output, so they're corrected as one half vector, from the
	/// output and back to it in NEON: turned into integers one at a time they'd each go through the core registers,
	/// which stalls the A9 (a value moving from the NEON registers to the core ones)
	[[gnu::always_inline]] void blep(int32_t before, float t, float jump) {
		const int32_t at = before + 1; // where the sample before went out; the one after's next to it
		if (at + 1 >= n) [[unlikely]] {
			const float u = 1.f - t;
			add(before, 0.5f * jump * t * t);
			add(before + 1, -0.5f * jump * u * u);
			return;
		}
		// {t, 1 − t}, squared, by half the jump, onto the first and off the second
		const ArgonHalf<float> away = ArgonHalf<float>{0.f, 1.f}.MultiplyAdd(ArgonHalf<float>{1.f, -1.f}, t);
		const ArgonHalf<float> values = (away * away) * (ArgonHalf<float>{0.5f, -0.5f} * jump);
		ArgonHalf<float> levels =
		    ArgonHalf<float>{gain.at(at)}.MultiplyAdd(ArgonHalf<float>{0.f, 1.f}, gain.per_sample);
		if (multipliers != nullptr) {
			levels = levels * ArgonHalf<float>::Load(multipliers + at);
		}
		(ArgonHalf<int32_t>::Load(out + at) + (values * levels).ConvertTo<int32_t>()).StoreTo(out + at);
	}
};

/// Whether the step from @p prev to @p now crosses @p edge, and how
struct Crossing {
	bool crossed;
	bool forward;      ///< The phase rose (else FM ran it backwards)
	float t;           ///< How far past the edge @p now is, as a share of the step
	uint32_t distance; ///< The step's size, UQ32
};

/// The step from @p prev to @p now, tested for @p edge. Forward the edge is crossed if it's in (prev, now], backward
/// if it's in (now, prev]. @p per_distance is 1 / the step's size (reciprocals())
[[gnu::always_inline]] inline Crossing crossing(uint32_t prev, uint32_t now, uint32_t edge, float per_distance) {
	const auto step = static_cast<int32_t>(now - prev);
	const bool forward = step > 0;
	const uint32_t distance = forward ? static_cast<uint32_t>(step) : 0u - static_cast<uint32_t>(step);
	const uint32_t gate = forward ? now - edge : prev - edge;
	const uint32_t past = forward ? now - edge : edge - now;
	const float t = distance != 0 ? std::min(static_cast<float>(past) * per_distance, 1.f) : 0.f;
	return {.crossed = distance != 0 && gate < distance, .forward = forward, .t = t, .distance = distance};
}

/// 1 / @p a and 1 / @p b, in lanes 0 and 1, each within about 3e-7: NEON's estimate and two Newton steps, side by
/// side. The VFP's divide takes about 15 cycles and holds up whatever comes after it
[[gnu::always_inline]] inline Argon<float> reciprocals(uint32_t a, uint32_t b) {
	Argon<uint32_t> values{a}; // (b set as a lane: built from 4 scalars, it goes through the stack)
	values.GetLane<1>() = b;
	return neon::reciprocal<2>(values.ConvertTo<float>());
}

/// The reciprocal for_each_crossing() estimates with: 2^32 / increment, from @p reciprocal's lane 0, 1 / increment,
/// rounded down a little so its estimates never overshoot: by 1e-5, where the reciprocal (reciprocals(), within 3e-7)
/// and the arithmetic here (two roundings, each within 6e-8) could raise it by less than 5e-7. In NEON, with one move
/// to the core registers at the end (which stalls the A9), so once a block, not per crossing
[[gnu::always_inline]] inline uint32_t per_increment_estimate(Argon<float> reciprocal) {
	Argon<uint32_t> estimate = // (not const: GetLane() needs it so)
	    (reciprocal * (0x1p32f * 0.99999f)).Min(Argon<float>{0x1p32f - 256.f}).ConvertTo<uint32_t>();
	return estimate.GetLane<0>();
}
/// The same for @p increment
inline uint32_t per_increment_estimate(uint32_t increment) {
	return per_increment_estimate(reciprocals(increment, 1u));
}

/// Call @p f(k, past) for each sample k of an @p n sample block whose phase is the first past a crossing of @p edge,
/// in order. @p past is how far past the edge sample k is, in phase units, exactly.
///
/// All integer: on the A9 a value moving from the VFP/NEON registers to the core ones (a float estimate turned into a
/// count, or a float compare's flags) stalls for about 20 cycles, so the steps between crossings never touch floats.
/// @param phase The phase before the block (sample k plays at phase + (k + 1) · increment)
/// @param per_increment per_increment_estimate(increment)
template <typename F>
[[gnu::always_inline]] inline void for_each_crossing(int32_t n, uint32_t phase, uint32_t edge, uint32_t increment,
                                                     uint32_t per_increment, F&& f) {
	uint32_t x = phase - edge; // the phase measured from the edge
	int32_t k = -1;
	while (true) {
		// The next crossing is floor(y / increment) + 1 samples on. The estimate from the reciprocal is never over
		// that (per_increment_estimate()) and, for a crossing in the block, at most a couple under: the remainder fixes
		// it up exactly. In 32 bits: the estimate times the increment is no more than y
		const uint32_t y = ~x;
		uint32_t quotient = multiply_u32xu32_rshift32(y, per_increment);
		if (quotient >= static_cast<uint32_t>(n - k + 1)) {
			return;
		}
		uint32_t remainder = y - (quotient * increment);
		while (remainder >= increment) {
			quotient++;
			remainder -= increment;
		}
		k += static_cast<int32_t>(quotient) + 1;
		if (k >= n) {
			return;
		}
		x = increment - 1 - remainder;
		f(k, x);
	}
}

/// Band limiting on a ramp: the corrections for an @p n sample stretch of a unit whose sample k was read at
/// @p phase + (k + 1) · @p increment, crossing @p edges. Sample 0's step starts at the phase the last sample was really
/// read at (@p previous), which after a warped block isn't where the ramp left off, so it's tested on its own; the
/// rest step from edge to edge.
/// @param first The block's sample the stretch starts at (a synced unit's stretches between restarts)
[[gnu::noinline]] inline void band_limit_ramp(Corrections& to, int32_t first, int32_t n, uint32_t previous,
                                              uint32_t phase, uint32_t increment, const EdgeList& edges) {
	if (increment == 0) {
		return;
	}
	// Sample 0's step, its size for its crossings' place in it (crossing()), and the increment's for the rest's
	// (and for_each_crossing()'s estimate): the two reciprocals together
	const uint32_t now = phase + increment;
	const auto first_step = static_cast<int32_t>(now - previous);
	const Argon<float> per = reciprocals(increment, first_step > 0 ? static_cast<uint32_t>(first_step)
	                                                               : 0u - static_cast<uint32_t>(first_step));
	const float reciprocal = scalar_lane<0>(per);
	const float per_distance = scalar_lane<1>(per);
	const uint32_t per_increment = per_increment_estimate(per);
	for (const Edge& edge : edges) {
		const Crossing step = crossing(previous, now, edge.phase, per_distance);
		if (step.crossed) {
			// Going backwards the sample before the crossing has the value after the edge
			to.blep(first - 1, step.t, step.forward ? edge.jump : -edge.jump);
		}
		for_each_crossing(n, phase, edge.phase, increment, per_increment, [&](int32_t k, uint32_t past) {
			if (k == 0) {
				return; // done above
			}
			to.blep(first + k - 1, std::min(static_cast<float>(past) * reciprocal, 1.f), edge.jump);
		});
	}
}

/// One step's correction for @p edge, if the step into sample @p k (from @p before to @p now) crosses it
[[gnu::always_inline]] inline void correct_step(Corrections& to, int32_t k, uint32_t before, uint32_t now,
                                                const Edge& edge) {
	// Forward the edge is crossed if it's in (before, now], backward (now, before]
	const auto step = static_cast<int32_t>(now - before);
	const bool is_forward = step > 0;
	const uint32_t distance = is_forward ? static_cast<uint32_t>(step) : 0u - static_cast<uint32_t>(step);
	const uint32_t gate = is_forward ? now - edge.phase : before - edge.phase;
	if (gate >= distance) {
		return;
	}
	const uint32_t past = is_forward ? now - edge.phase : edge.phase - now;
	// How far past the edge, as a share of the step: by a refined reciprocal estimate, not a divide
	Argon<float> per_distance = neon::reciprocal<1>(Argon<float>{static_cast<float>(distance)});
	const float t = std::min(static_cast<float>(past) * per_distance.GetLane<0>(), 1.f);
	// Going backwards the sample before the crossing has the value after the edge
	to.blep(k - 1, t, is_forward ? edge.jump : -edge.jump);
}

/// Crossings found in a block, corrected 4 at a time: a correction is a chain of steps each waiting on the last, so on
/// its own a crossing mostly waits. Only for ones both of whose samples go out this block, unmultiplied.
///
/// A crossing is kept as integers, straight from the core registers, and its corrections are added to the output there
/// too, so nothing moves from the NEON registers to the core ones but through memory
class CrossingBatch {
public:
	explicit CrossingBatch(const Corrections& to) : out_{to.out}, gain_{to.gain} {}

	/// Sample @p k (below the block's last) was read @p past beyond an edge, after a step of @p step, both signed and
	/// negative going backwards. The edge jumps by @p jump, read forwards
	[[gnu::always_inline]] void add(int32_t k, uint32_t past, uint32_t step, float jump) {
		samples_[count_] = k;
		past_[count_] = static_cast<int32_t>(past);
		steps_[count_] = static_cast<int32_t>(step);
		jumps_[count_] = jump;
		if (++count_ == kMost) {
			flush();
		}
	}

	/// Corrects the output for those added since the last time
	[[gnu::noinline]] void flush() {
		alignas(16) std::array<int32_t, kMost> before;
		alignas(16) std::array<int32_t, kMost> after;
		for (size_t i = 0; i < count_; i += 4) { // (whole vectors: past the count, whatever's there, not added below)
			// As correct_step() and Corrections::blep(). Going backwards both signs change, so their quotient doesn't,
			// and the sample before the crossing has the value after the edge, so the jump's sign does
			const Argon<int32_t> step = Argon<int32_t>::Load(&steps_[i]);
			const Argon<float> steps = step.ConvertTo<float>();
			const Argon<float> past = Argon<int32_t>::Load(&past_[i]).ConvertTo<float>();
			const Argon<float> half_jump =
			    (Argon<float>::Load(&jumps_[i]) * 0.5f).As<uint32_t>().BitwiseXor(sign(step)).As<float>();
			const Argon<float> level = Argon<float>{gain_.start}.MultiplyAdd(
			    Argon<int32_t>::Load(&samples_[i]).ConvertTo<float>(), gain_.per_sample);
			const Argon<float> t = (past * neon::reciprocal<1>(steps)).Min(Argon<float>{1.f});
			const Argon<float> u = Argon<float>{1.f} - t;
			// Sample k's level is at k + 1, where k is the place the sample before the crossing went out
			const Argon<float> first = half_jump * (level + Argon<float>{gain_.per_sample});
			const Argon<float> second = half_jump * (level + Argon<float>{2.f * gain_.per_sample});
			((t * t) * first).ConvertTo<int32_t>().StoreTo(&before[i]);
			((u * u) * second).ConvertTo<int32_t>().StoreTo(&after[i]);
		}
		for (size_t i = 0; i < count_; i++) {
			int32_t* at = out_ + samples_[i];
			at[0] += before[i];
			at[1] -= after[i];
		}
		count_ = 0;
	}

private:
	static constexpr size_t kMost = 16;

	/// Each lane of @p x's sign bit
	[[gnu::always_inline]] static Argon<uint32_t> sign(Argon<int32_t> x) {
		return x.As<uint32_t>() & Argon<uint32_t>{0x80000000u};
	}

	int32_t* out_;
	OutputGain gain_;
	size_t count_ = 0;
	alignas(16) std::array<int32_t, kMost> samples_; // (these not zeroed: only the first count_ are set)
	alignas(16) std::array<int32_t, kMost> past_;
	alignas(16) std::array<int32_t, kMost> steps_;
	alignas(16) std::array<float, kMost> jumps_;
};

/// Which steps of a block cross @p first, and with @p kTwo which cross @p second, into @p crossed: a byte a sample, its
/// top bit set if its step crosses the first, the next bit if it crosses the second (junk without). Every step is
/// tested, 8 at a time. The phases as band_limit_recorded()'s.
///
/// The test: with a = the phase before − the edge, and b = the phase now − the edge, a step forward crosses the edge if
/// b wrapped round past a (b < a, unsigned) and a step back does if it didn't: so if b < a differs from the step's sign
template <bool kTwo>
[[gnu::always_inline]] inline void mark_crossings(uint32_t* crossed, const uint32_t* crossed_end, uint32_t previous,
                                                  const uint32_t* phases, uint32_t first, uint32_t second) {
	using Phases = Vec8<uint32_t>;
	const Argon<uint32_t> first_edge{first};
	const Argon<uint32_t> second_edge{second};
	Argon<uint32_t> last{previous}; // the vector before
	for (; crossed != crossed_end; crossed += 2, phases += 8) {
		const Phases now = Phases::Load(phases);
		const Phases before{last.Extract<3>(now.a), now.a.Extract<3>(now.b)};
		last = now.b;
		const Phases step = now - before;
		// In each lane's top bit, whether the step crosses @p edge: b − a halved keeps its borrow there, set if b < a
		const auto crosses = [&](Argon<uint32_t> edge) __attribute__((always_inline)) -> Phases {
			return {(now.a - edge).SubtractHalve(before.a - edge) ^ step.a,
			        (now.b - edge).SubtractHalve(before.b - edge) ^ step.b};
		};
		Phases marks = crosses(first_edge);
		if constexpr (kTwo) {
			const Phases others = crosses(second_edge);
			marks = {marks.a.template ShiftRightInsert<1>(others.a), marks.b.template ShiftRightInsert<1>(others.b)};
		}
		const Argon<uint16_t> halves{marks.a.template ShiftRightNarrow<16>(), marks.b.template ShiftRightNarrow<16>()};
		halves.template ShiftRightNarrow<8>().template As<uint32_t>().StoreTo(crossed);
	}
}

/// Band limiting for a unit read at any phases: an FM'd oscillator's, its ramp plus a sine's offsets. Sample k was read
/// at @p phases[k] (room for n rounded up to 8), the one before the block at @p previous. @p to has no multipliers.
///
/// The steps that cross an edge are marked (mark_crossings()), two edges at a time, and then only those are corrected.
/// So finding the crossings costs the same whatever the FM's depth or the pitch, and only the crossings themselves cost
/// more. docs/dev/fm_edge_correction.md has the reasons, and what else was considered.
[[gnu::noinline]] inline void band_limit_recorded(Corrections& to, int32_t n, uint32_t previous, const uint32_t* phases,
                                                  const EdgeList& edges) {
	alignas(8) std::array<uint32_t, kMaxBlock / 4> crossed;
	const uint32_t* const crossed_end = crossed.data() + (2 * ((n + 7) / 8));
	CrossingBatch batch{to};
	for (const Edge* edge = edges.begin(); edge < edges.end(); edge += 2) {
		uint32_t bits = 0x80808080u; // the marks to look at
		if (edge + 1 != edges.end()) {
			bits = 0xC0C0C0C0u;
			mark_crossings<true>(crossed.data(), crossed_end, previous, phases, edge[0].phase, edge[1].phase);
		}
		else {
			mark_crossings<false>(crossed.data(), crossed_end, previous, phases, edge->phase, 0u);
		}
		int32_t i = 0;
		for (const uint32_t* mark = crossed.data(); mark != crossed_end; mark += 2, i += 8) {
			// The 8 samples' marks as one word: a byte for samples i + j and i + 4 + j, the later one's in its top
			// half. In each half the higher bit is the first edge's
			for (uint32_t marks = ((mark[0] & bits) >> 4) | (mark[1] & bits); marks != 0; marks &= marks - 1) {
				const auto bit = static_cast<int32_t>(std::countr_zero(marks));
				const int32_t k = i + (bit >> 3) + (bit & 4);
				const Edge& crossed_edge = edge[(bit & 1) ^ 1];
				const uint32_t before = k > 0 ? phases[k - 1] : previous;
				if (k < n - 1) [[likely]] {
					batch.add(k, phases[k] - crossed_edge.phase, phases[k] - before, crossed_edge.jump);
				}
				else if (k == n - 1) {
					correct_step(to, k, before, phases[k], crossed_edge); // the sample after it is held, not out yet
				}
			}
		}
	}
	batch.flush();
}

} // namespace driver_internal

/// A value ramped across a block, handed out a vector at a time as a unit streams (a warper's depth): sample k's is
/// start + (k + 1) · (end − start) / n. In float, or in 32 bit integers for one that wraps (a phase)
template <class T = float>
struct StreamedRamp {
	/// From where it starts and ends, @p ends' lanes 0 and 1 (a warp's, worked out in NEON, so the ramp is too)
	/// @param per_n 1 / the block's length
	StreamedRamp(Argon<float> ends, float per_n)
	requires(std::is_same_v<T, float>)
	    : StreamedRamp{Argon<float>{ends.GetLane<0>()},
	                   (Argon<float>{ends.GetLane<1>()} - Argon<float>{ends.GetLane<0>()}) * per_n} {}
	/// From its value before the block and its step a sample, each in every lane
	StreamedRamp(Argon<T> start, Argon<T> per_sample) {
		if constexpr (kWraps) {
			const Argon<Unsigned> from = start.template As<Unsigned>();
			const Argon<Unsigned> by = per_sample.template As<Unsigned>();
			lanes = from.MultiplyAdd(Argon<Unsigned>{Unsigned{1}, Unsigned{2}, Unsigned{3}, Unsigned{4}}, by)
			            .template As<T>();
			Argon<uint32_t> bits = (by * Unsigned{4}).template As<uint32_t>(); // (not const: GetLane() needs it so)
			step = bits.GetLane<0>();
		}
		else {
			lanes = start.MultiplyAdd(Argon<T>{T{1}, T{2}, T{3}, T{4}}, per_sample);
			Argon<uint32_t> bits = (per_sample * T{4}).template As<uint32_t>(); // (not const: GetLane() needs it so)
			step = bits.GetLane<0>();
		}
	}
	/// The values for the next 4 or 8 samples (@p V), and on past them. (The step broadcast where it's used,
	/// splat_here(), so the loop holds no register for it)
	template <class V = Vec8<T>>
	[[gnu::always_inline]] V next() {
		const Argon<T> by = splat_here(step).template As<T>(); // once: each splat_here() is an instruction
		if constexpr (std::is_same_v<V, Argon<T>>) {
			const V now = lanes;
			lanes = wrapping_add(lanes, by);
			return now;
		}
		else {
			const V now{lanes, wrapping_add(lanes, by)};
			lanes = wrapping_add(now.b, by);
			return now;
		}
	}
	Argon<T> lanes;
	/// The step a vector, as its bits in a core register for splat_here(), moved there once: each move from a VFP or
	/// NEON register stalls the A9. Held as a float, GCC kept it in a VFP register as well and moved it again after the
	/// loop
	uint32_t step;

private:
	/// An integer ramp may be a phase, which wraps round, and signed arithmetic mustn't: so it's worked out as
	/// unsigned, which has the same bits and the same instructions (wrapping_add())
	static constexpr bool kWraps = std::is_integral_v<T> && std::is_signed_v<T>;
	using Unsigned = std::make_unsigned_t<std::conditional_t<kWraps, T, int32_t>>;
};

/// A unit rendered a vector at a time, one sample late: next() renders the next 4 or 8 output samples, the held one
/// first, and finish() moves the unit on once the block's done. No band limiting: stream_unit()'s caller corrects what
/// it needs to.
///
/// It keeps the core's Coeffs by reference, not a copy: the caller works them out once a block and keeps them for as
/// long as the stream. A copy made the stream as big as the core's Coeffs, and past a size GCC won't split an object
/// into registers, so then every member the loop updates (the ramp, the last vector) went to the stack every pass
template <OscillatorCore C>
class UnitStream {
public:
	UnitStream(const typename C::Coeffs& coeffs, uint32_t increment, const UnitState& state)
	    : coeffs_{coeffs}, ramp_{Argon<uint32_t>{state.phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment)},
	      step_{increment * 4}, increment_{increment}, before_{state.held} {}

	/// The block's samples i to i + 3 (@p V Vec4<float>) or i + 7 (Vec8<float>) out, read where @p source says: the
	/// sample before, then all but the last of those rendered now (one sample late)
	template <class V, class Source>
	[[gnu::always_inline]] V next(int32_t i, Source& source) {
		using Phases = UintOf<V>;
		Phases read = ramp<Phases>();
		source.read(i, read);
		const V now = C::evaluate(coeffs_, Lanes<V>{read});
		if constexpr (std::is_same_v<V, Vec4<float>>) {
			const V out = before_.Extract<3>(now); // {before[3], now[0], now[1], now[2]}
			before_ = now;
			ramp_ = ramp_ + step_;
			return out;
		}
		else {
			const V out{before_.Extract<3>(now.a), now.a.template Extract<3>(now.b)};
			before_ = now.b;
			ramp_ = ramp_ + step_ + step_;
			return out;
		}
	}

	/// After @p n samples read as @p source said: moves @p state's read phase to where sample n − 1 was read (the
	/// source says, after the block: the stream doesn't track it), and its running phase to where @p source leaves it.
	/// Returns the block's last sample, for the caller to hold once it's done with it
	template <class Source>
	float finish(int32_t n, const Source& source, UnitState& state) const {
		// The block's last sample, from the last vector through memory: its lane picked at run time, once a block. Not
		// zeroed: it's all written
		alignas(16) std::array<float, 4> last;
		before_.StoreTo(last.data());
		const uint32_t ramp_end = state.phase + (increment_ * static_cast<uint32_t>(n));
		const uint32_t last_read = source.last_read(ramp_end, n);
		state.read_phase = last_read;
		state.phase = source.phase_after(ramp_end, last_read);
		return last[(n - 1) & 3];
	}

private:
	/// Its own ramp, as wide as @p Phases
	template <class Phases>
	[[nodiscard]] Phases ramp() const {
		if constexpr (std::is_same_v<Phases, Argon<uint32_t>>) {
			return ramp_;
		}
		else {
			return {ramp_, ramp_ + step_};
		}
	}

	const typename C::Coeffs& coeffs_;
	Argon<uint32_t> ramp_;
	Argon<uint32_t> step_;
	uint32_t increment_;
	Argon<float> before_; ///< The last vector rendered (before the block, only lane 3 is read: the held sample)
};

/// Where a unit's samples are read in stream_unit(), its phase source:
///  - read(i, phases): moves @p phases (4 or 8: Argon<uint32_t> or Vec8<uint32_t>) from the unit's own ramp for
///    samples i on to where they're read
///  - last_read(ramp_end, n): where sample n − 1 of an n sample block was read, given where the unit's own ramp ends:
///    worked out once the block's done, so the loop doesn't carry it (a register, or a store to the stack every pass)
///  - phase_after(ramp_end, last_read): the unit's running phase after the block (UnitState::phase), given where its
///    own ramp ends and where its last sample was read
///  - band_limit<C>(to, n, previous, phase, increment, coeffs): the corrections (Corrections) for core C read as it
///    says. @p previous is where the sample before the block was read, @p phase the unit's running phase before it
///  - optionally `multipliers` and scale(i, levels): what the unit's output samples are multiplied by on their way
///    out, on top of their gain, and the levels for the block's samples from i on multiplied (Multiplied)
///
/// PlainRamp (nothing warps it), StoredOffsets and RecordedOffsets (an FM warper's offsets), Multiplied (a ring
/// warper's multipliers), SyncedPhase (warps/sync.h: restarted where a sync warper's master wraps).
struct PlainRamp {
	template <class Phases>
	[[gnu::always_inline]] static void read(int32_t /*i*/, Phases& /*phases*/) {}
	static uint32_t last_read(uint32_t ramp_end, int32_t /*n*/) { return ramp_end; }
	static uint32_t phase_after(uint32_t ramp_end, uint32_t /*last_read*/) { return ramp_end; }

	template <OscillatorCore C>
	static void band_limit(driver_internal::Corrections& to, int32_t n, uint32_t previous, uint32_t phase,
	                       uint32_t increment, const typename C::Coeffs& coeffs) {
		if constexpr (!kSmoothCore<C>) {
			driver_internal::band_limit_ramp(to, 0, n, previous, phase, increment, C::edges(coeffs));
		}
	}
};

/// A block of silence, Q31, for render_unit_into() to add onto (silence()). The first unit
/// into a block that's to be overwritten adds onto this rather than the block, so the block needn't be cleared first,
/// nor the unit's loop read back what was just stored (on the A9 a NEON load waits for a store to the same place to
/// drain)
alignas(16) inline constexpr std::array<int32_t, kMaxBlock> kSilence{};
inline const int32_t* silence() {
	return kSilence.data();
}

/// Its own ramp plus a block of phase offsets: an FM warper's (FmWarp::render()), on a smooth core, which has
/// nothing to band limit (RecordedOffsets for one with edges)
struct StoredOffsets {
	const uint32_t* offsets; ///< Room for the block rounded up to 4

	template <class Phases>
	[[gnu::always_inline]] void read(int32_t i, Phases& phases) const {
		phases = phases + Phases::Load(offsets + i);
	}
	uint32_t last_read(uint32_t ramp_end, int32_t n) const { return ramp_end + offsets[n - 1]; }
	static uint32_t phase_after(uint32_t ramp_end, uint32_t /*last_read*/) { return ramp_end; }

	template <OscillatorCore C>
	static void band_limit(driver_internal::Corrections& /*to*/, int32_t /*n*/, uint32_t /*previous*/,
	                       uint32_t /*phase*/, uint32_t /*increment*/, const typename C::Coeffs& /*coeffs*/) {
		static_assert(kSmoothCore<C>, "a core with edges is read through RecordedOffsets, which band limits it");
	}
};

/// StoredOffsets for a core with edges: as it reads, it leaves where each sample was read in place of its offset (a
/// store a vector), and band limits from that record (band_limit_recorded())
struct RecordedOffsets {
	uint32_t* offsets; ///< An FM warper's, room for the block rounded up to 8: after the block, its read phases

	template <class Phases>
	[[gnu::always_inline]] void read(int32_t i, Phases& phases) const {
		phases = phases + Phases::Load(offsets + i);
		phases.StoreTo(offsets + i);
	}
	uint32_t last_read(uint32_t /*ramp_end*/, int32_t n) const { return offsets[n - 1]; }
	static uint32_t phase_after(uint32_t ramp_end, uint32_t /*last_read*/) { return ramp_end; }

	template <OscillatorCore C>
	void band_limit(driver_internal::Corrections& to, int32_t n, uint32_t previous, uint32_t /*phase*/,
	                uint32_t /*increment*/, const typename C::Coeffs& coeffs) const {
		driver_internal::band_limit_recorded(to, n, previous, offsets, C::edges(coeffs));
	}
};

/// On its own ramp, every output sample multiplied by a block of multipliers: a ring warper's (RingWarp::render()).
/// After the band limiting, as its corrections are multiplied too. By output sample, so the sample held from the last
/// block gets this block's first multiplier, as it goes out now
struct Multiplied : PlainRamp {
	explicit Multiplied(const float* multipliers) : multipliers{multipliers} {}
	const float* multipliers; ///< Room for the block rounded up to 4

	/// @p levels, the levels the block's output samples @p i on go out at, multiplied
	template <class V>
	[[gnu::always_inline]] V scale(int32_t i, V levels) const {
		return levels * V::Load(multipliers + i);
	}
};

/// The one pass under every unit: renders @p C over a block one sample late (UnitStream), read where @p source says,
/// handing the output samples to @p consume(i, samples) as they're made: the block's samples i on, 8 at a time
/// (Vec8<float>) while there's room, then 4 (Argon<float>). The last pass is whole, past n: room for n rounded up to 4.
/// Returns the block's last sample, for the caller to hold.
/// @param coeffs C::coeffs(params), worked out by the caller
template <OscillatorCore C, class Source, class Consume>
[[gnu::always_inline]] inline float stream_unit(const typename C::Coeffs& coeffs, int32_t n, uint32_t increment,
                                                Source& source, UnitState& state, Consume&& consume) {
	UnitStream<C> unit{coeffs, increment, state};
	int32_t i = 0;
	for (; i + 4 < n; i += 8) {
		consume(i, unit.template next<Vec8<float>>(i, source));
	}
	if (i < n) {
		consume(i, unit.template next<Vec4<float>>(i, source));
	}
	return unit.finish(n, source, state);
}

/// Render one block of the core @p C, read where @p source says, straight into an output. One pass (stream_unit()):
/// each sample is rendered, scaled by @p gain and added to (or stored over) @p out as Q31, with nothing in between. If
/// @p band_limit, the corrections (a couple a crossing: the source finds them) are then added to the output where they
/// land, each at its sample's gain; one on the block's last sample goes into the sample held for the next. One sample
/// late: the block's output is the sample held from the last block and the first n − 1 of this one.
/// @tparam kAdd Whether to add to @p onto or overwrite @p out
/// @param out Room for n rounded up to 4: the block's last vector is written whole, past n with whatever's there
/// @param increment The per-sample phase increment, UQ32, below 2^31 (Nyquist)
/// @param params The core's, for the block
/// @param onto What it adds its samples to (if @p kAdd), a sample apart: @p out (null), or silence() to overwrite it
/// Inlined into its caller, always: the phase source is passed by reference, and out of line its state would live in
/// memory, loaded and stored every pass
template <OscillatorCore C, bool kAdd, class Source>
[[gnu::always_inline]] inline void render_unit_into(int32_t* out, int32_t n, uint32_t increment,
                                                    const BlockParams& params, OutputGain gain, bool band_limit,
                                                    Source& source, UnitState& state, const int32_t* onto = nullptr) {
	if (n == 0) {
		return;
	}
	const int32_t* const added = onto != nullptr ? onto : out;
	const typename C::Coeffs coeffs = C::coeffs(params);
	const uint32_t previous = state.read_phase; // for the band limiting, which needs where the block started
	const uint32_t phase = state.phase;
	Argon<float> scale = gain.lanes();
	// With multipliers the loops are a register short: they broadcast the levels' step where it's used (splat_here())
	constexpr bool kScaled = requires { source.multipliers; };
	const float per_vector = gain.per_sample * 4.f;
	const Argon<float> held_step{per_vector};
	[[maybe_unused]] const uint32_t step_bits = kScaled ? std::bit_cast<uint32_t>(per_vector) : 0u;
	auto to_out = [&]<class V>(int32_t i, V samples) __attribute__((always_inline)) {
		Argon<float> scale_step = held_step;
		if constexpr (kScaled) {
			scale_step = splat_here(step_bits).As<float>();
		}
		using Q = VecLike<V, int32_t>;
		V level = widen<V>(scale);
		if constexpr (!std::is_same_v<V, Argon<float>>) {
			level.b = scale + scale_step;
		}
		V samples_level = level;
		if constexpr (requires { source.scale(i, level); }) {
			// (The level multiplied, not the samples: it's ready while the core's still working the samples out)
			samples_level = source.scale(i, level);
		}
		Q q = (samples * samples_level).template ConvertTo<int32_t>();
		if constexpr (kAdd) {
			q = wrapping_add(q, Q::Load(added + i)); // as NEON adds: past full scale, it wraps round
		}
		q.StoreTo(out + i);
		if constexpr (std::is_same_v<V, Argon<float>>) {
			scale = scale + scale_step;
		}
		else {
			scale = level.b + scale_step;
		}
	};
	float held = stream_unit<C>(coeffs, n, increment, source, state, to_out);

	if (band_limit) {
		driver_internal::Corrections corrections{
		    .out = out, .n = n, .gain = gain, .multipliers = nullptr, .held = held};
		if constexpr (requires { source.multipliers; }) {
			corrections.multipliers = source.multipliers;
		}
		source.template band_limit<C>(corrections, n, previous, phase, increment, coeffs);
		held = corrections.held;
	}
	state.held = held;
}

} // namespace deluge::dsp::fixed::analog
