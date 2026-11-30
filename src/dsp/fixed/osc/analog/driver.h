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

#include "dsp/fixed/osc/analog/core.h"
#include "dsp/fixed/osc/analog/effects.h"
#include "dsp/fixed/osc/analog/state.h"
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <type_traits>

/// @file
/// @brief The driver: renders any oscillator core under any effects, band limited.
///
/// It is the only code that knows about both cores and effects, and it's templated only on the core. A block is:
///  1. **Phase.** With no phase effect and no feedback the read phase is a ramp, made in registers. With a phase
///     effect, the read phase φ′[i] = ramp + offset[i] is written to scratch first. With feedback each sample's φ′
///     needs the samples before it, so the block renders one sample at a time, keeping φ′ in scratch the same way.
///  2. **Naive pass.** The core's evaluate() over lanes of φ′ and the ramped params, 4 samples at a time.
///  3. **Band limiting**, on the core's output (before any output effect), at the core's edges:
///     - on a ramp, by stepping from edge to edge: it costs per edge, so next to nothing for low notes;
///     - on a stored φ′, by testing every step φ′[i−1] → φ′[i] for a crossing, branch-free, 4 samples at a time. The
///       step is signed, so FM that runs the phase backwards still finds its edges.
///     Each edge's size comes from evaluating the core either side of it at that sample's params, so the core only
///     says where its edges are.
///
/// **One sample late.** A crossing's correction also lands on the sample before it, which at a block's first sample
/// is the previous block's last. So every unit holds its last sample back until the next block: a block's output is
/// the held sample and its own first n − 1. A crossing is always handled in the block holding the sample after it,
/// whichever path rendered the sample before.
namespace deluge::dsp::fixed::analog {

/// Feedback's phase offset is at most this many cycles each way, hard clipped as the FM synth mode clips its
/// operators' feedback (tanh aliases)
inline constexpr float kFeedbackClip = 0.125f;

/// How a unit's feedback is worked out
enum class FeedbackPath : uint8_t {
	/// From the last two samples, as the FM synth mode's operators: exact, but serial, one sample at a time
	EXACT,
	/// From the samples 4 and 5 back: 4 samples at a time like any other path, but the feedback lags 3 samples more,
	/// which shifts the timbre more the higher the note
	LAGGED,
};

namespace driver_internal {

/// One param ramped across a block: one sample's value, or walked 4 samples at a time with a Cursor
class ParamRamp {
public:
	/// @param per_n 1 / the block's length
	ParamRamp(BlockParams::Ramp ramp, float per_n) : start_{ramp.start}, per_sample_{(ramp.end - ramp.start) * per_n} {}

	/// Sample @p k's value
	[[nodiscard]] float at(int32_t k) const { return start_ + (per_sample_ * static_cast<float>(k + 1)); }

	/// Walks the ramp 4 samples at a time. Made in the loop that reads it, so a param the core never reads costs
	/// nothing
	class Cursor {
	public:
		explicit Cursor(const ParamRamp& ramp)
		    : value_{Argon<float>{ramp.start_}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, ramp.per_sample_)},
		      step_{ramp.per_sample_ * 4.f} {}
		/// The next 4 samples' values
		[[nodiscard]] Argon<float> lanes() const { return value_; }
		void advance() { value_ = value_ + step_; }

	private:
		Argon<float> value_;
		Argon<float> step_;
	};
	[[nodiscard]] Cursor cursor() const { return Cursor{*this}; }

	/// The same ramp from sample @p first on, as if that were sample 0
	[[nodiscard]] ParamRamp from(int32_t first) const {
		ParamRamp later = *this;
		later.start_ = at(first - 1);
		return later;
	}

private:
	float start_;
	float per_sample_;
};

/// The three params' ramps
class ParamRamps {
public:
	/// @param per_n 1 / the block's length
	ParamRamps(const BlockParams& params, float per_n)
	    : timbre_{params.timbre, per_n}, colour_{params.colour, per_n}, shape_{params.shape, per_n}, per_n_{per_n} {}

	/// Walks all three 4 samples at a time
	class Cursor {
	public:
		explicit Cursor(const ParamRamps& ramps)
		    : timbre_{ramps.timbre_}, colour_{ramps.colour_}, shape_{ramps.shape_} {}
		/// Lanes for the next 4 samples at @p phase
		[[nodiscard]] Lanes lanes(Argon<uint32_t> phase) const {
			return {.phase = phase, .timbre = timbre_.lanes(), .colour = colour_.lanes(), .shape = shape_.lanes()};
		}
		void advance() {
			timbre_.advance();
			colour_.advance();
			shape_.advance();
		}

	private:
		ParamRamp::Cursor timbre_;
		ParamRamp::Cursor colour_;
		ParamRamp::Cursor shape_;
	};
	[[nodiscard]] Cursor cursor() const { return Cursor{*this}; }

	/// Lanes at sample @p k's params, all four lanes at @p phase
	[[nodiscard]] Lanes lanes_at(Argon<uint32_t> phase, int32_t k) const {
		return {.phase = phase,
		        .timbre = Argon<float>{timbre_.at(k)},
		        .colour = Argon<float>{colour_.at(k)},
		        .shape = Argon<float>{shape_.at(k)}};
	}
	/// 1 / the block's length
	[[nodiscard]] float per_n() const { return per_n_; }

	/// The ramps over samples @p first to @p end − 1 only, as if they were a block of their own (a synced unit's
	/// stretch between restarts)
	[[nodiscard]] ParamRamps part(int32_t first, int32_t end) const {
		ParamRamps part = *this;
		part.timbre_ = timbre_.from(first);
		part.colour_ = colour_.from(first);
		part.shape_ = shape_.from(first);
		part.per_n_ = 1.f / static_cast<float>(end - first);
		return part;
	}

private:
	ParamRamp timbre_;
	ParamRamp colour_;
	ParamRamp shape_;
	float per_n_;
};

/// How far around an edge the driver looks to measure a corner's slopes: 1/256 of a cycle
inline constexpr uint32_t kSlopeSpan = 1u << 24;
/// A slope measured over kSlopeSpan, per cycle
inline constexpr float kPerCycle = 4294967296.f / static_cast<float>(kSlopeSpan);

/// An edge's size at one sample's params, read forwards: the value's jump, and the slope's change per cycle
struct EdgeSize {
	float jump;
	float slope_change;
};

/// The size of the edge at @p phase, from evaluating the core around it
template <OscillatorCore C>
[[gnu::always_inline]] inline EdgeSize edge_size(const typename C::Coeffs& coeffs, const Lanes& at_params,
                                                 uint32_t phase) {
	// Just before the edge, at it (the value after), and a little way either side for the slopes
	Lanes around = at_params;
	around.phase = Argon<uint32_t>{phase - 1u, phase, phase - kSlopeSpan, phase + kSlopeSpan};
	Argon<float> v = C::evaluate(coeffs, around); // not const: Argon's GetLane needs it mutable
	const float before = v.GetLane<0>();
	const float after = v.GetLane<1>();
	const float left = v.GetLane<2>();
	const float right = v.GetLane<3>();
	return {.jump = after - before, .slope_change = ((right - after) - (before - left)) * kPerCycle};
}

/// An edge's size across a block: measured at the block's first and last params, and ramped between them. Params only
/// ever ramp linearly across a block, so this is close, and it costs two evaluations a block instead of one or two
/// every sample
struct BlockEdgeSize {
	EdgeSize start;
	EdgeSize per_sample; ///< The change from one sample to the next

	template <OscillatorCore C>
	static BlockEdgeSize measure(const typename C::Coeffs& coeffs, const ParamRamps& params, int32_t n,
	                             uint32_t phase) {
		const EdgeSize first = edge_size<C>(coeffs, params.lanes_at(Argon<uint32_t>{0u}, -1), phase);
		const EdgeSize last = edge_size<C>(coeffs, params.lanes_at(Argon<uint32_t>{0u}, n - 1), phase);
		const float per_n = params.per_n();
		return {.start = first,
		        .per_sample = {.jump = (last.jump - first.jump) * per_n,
		                       .slope_change = (last.slope_change - first.slope_change) * per_n}};
	}

	/// At sample @p k
	[[nodiscard]] EdgeSize at(int32_t k) const {
		const auto steps = static_cast<float>(k + 1);
		return {.jump = start.jump + (per_sample.jump * steps),
		        .slope_change = start.slope_change + (per_sample.slope_change * steps)};
	}
};

/// The polyBLEP for a jump of @p jump (after − before), @p t samples before the sample after @p before
[[gnu::always_inline]] inline void add_blep(float* before, float t, float jump) {
	const float u = 1.f - t;
	before[0] += 0.5f * jump * t * t;
	before[1] -= 0.5f * jump * u * u;
}

/// The polyBLAMP for a change of slope of @p change (after − before, per sample), as add_blep()
[[gnu::always_inline]] inline void add_blamp(float* before, float t, float change) {
	constexpr float kSixth = 1.f / 6.f;
	const float u = 1.f - t;
	before[0] += change * kSixth * t * t * t;
	before[1] += change * kSixth * u * u * u;
}

/// Whether the step from @p prev to @p now crosses @p edge, and how
struct Crossing {
	bool crossed;
	bool forward;      ///< The phase rose (else FM ran it backwards)
	float t;           ///< How far past the edge @p now is, as a share of the step
	uint32_t distance; ///< The step's size, UQ32
};

/// The step from @p prev to @p now, tested for @p edge. Forward the edge is crossed if it's in (prev, now], backward
/// if it's in (now, prev]
[[gnu::always_inline]] inline Crossing crossing(uint32_t prev, uint32_t now, uint32_t edge) {
	const auto step = static_cast<int32_t>(now - prev);
	const bool forward = step > 0;
	const uint32_t distance = forward ? static_cast<uint32_t>(step) : 0u - static_cast<uint32_t>(step);
	const uint32_t gate = forward ? now - edge : prev - edge;
	const uint32_t past = forward ? now - edge : edge - now;
	const float t = distance != 0 ? std::min(static_cast<float>(past) / static_cast<float>(distance), 1.f) : 0.f;
	return {.crossed = distance != 0 && gate < distance, .forward = forward, .t = t, .distance = distance};
}

/// The reciprocal for_each_crossing() estimates with: 2^32 / @p increment, rounded down a little so its estimates never
/// overshoot. One float-to-integer move, so once a block, not per crossing
[[gnu::always_inline]] inline uint32_t per_increment_estimate(uint32_t increment) {
	const float reciprocal = 1.f / static_cast<float>(increment);
	return static_cast<uint32_t>(std::min(reciprocal * 0x1p32f * 0.99999f, 0x1p32f - 256.f));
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
		// The next crossing is floor(y / increment) + 1 samples on. The estimate from the reciprocal is a little under
		// that, and the remainder fixes it up exactly
		const uint32_t y = ~x;
		auto quotient = static_cast<uint32_t>((static_cast<uint64_t>(y) * per_increment) >> 32);
		if (quotient >= static_cast<uint32_t>(n - k + 1)) {
			return;
		}
		int64_t remainder = static_cast<int64_t>(y) - static_cast<int64_t>(static_cast<uint64_t>(quotient) * increment);
		while (remainder < 0) {
			quotient--;
			remainder += increment;
		}
		while (remainder >= increment) {
			quotient++;
			remainder -= increment;
		}
		k += static_cast<int32_t>(quotient) + 1;
		if (k >= n) {
			return;
		}
		x = increment - 1 - static_cast<uint32_t>(remainder);
		f(k, x);
	}
}

/// Pass 2 on a ramp: the naive wave, phases made in registers. @p out is sample 0.
///
/// The loops take the core's Coeffs by value: by reference the compiler can't tell the output's stores don't change
/// them, so it rereads them every iteration and can't take a per-block branch in the core out of the loop
template <OscillatorCore C>
void render_ramp(float* out, int32_t n, uint32_t phase, uint32_t increment, const typename C::Coeffs coeffs,
                 const ParamRamps& ramps) {
	auto params = ramps.cursor();
	auto phases = Argon<uint32_t>{phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment);
	const Argon<uint32_t> step{increment * 4};
	for (int32_t i = 0; i < n; i += 4) {
		C::evaluate(coeffs, params.lanes(phases)).StoreTo(out + i);
		phases = phases + step;
		params.advance();
	}
}

/// Pass 3 on a ramp. Sample 0's step starts at the phase the last sample was really read at (@p previous), which
/// after a warped or fed-back block isn't where the ramp left off, so it's tested on its own; the rest step from edge
/// to edge. @p out is sample 0, and out[−1] the held sample
template <OscillatorCore C>
void band_limit_ramp(float* out, int32_t n, uint32_t previous, uint32_t phase, uint32_t increment,
                     const typename C::Coeffs& coeffs, const ParamRamps& params, const EdgeList& edges);

/// band_limit_ramp(), with each correction handed to @p add(sample, value) rather than added to a float block: sample
/// −1 is the one held from the last block. So the corrections can go wherever the samples went (render_unit_into()
/// puts them straight into its output). They're sparse, a couple a crossing
template <OscillatorCore C, class Sink>
void band_limit_ramp_to(Sink&& add, int32_t n, uint32_t previous, uint32_t phase, uint32_t increment,
                        const typename C::Coeffs& coeffs, const ParamRamps& params, const EdgeList& edges) {
	if (increment == 0) {
		return;
	}
	const float reciprocal = 1.f / static_cast<float>(increment);
	const float increment_cycles = static_cast<float>(increment) * 0x1p-32f;
	// 2^32 / increment, rounded down a little so the integer estimates in for_each_crossing never overshoot
	const uint32_t per_increment = per_increment_estimate(increment);
	// A correction, between sample `before` and the next: polyBLEP for a jump, polyBLAMP for a slope's change
	auto blep = [&](int32_t before, float t, float jump) {
		const float u = 1.f - t;
		add(before, 0.5f * jump * t * t);
		add(before + 1, -0.5f * jump * u * u);
	};
	auto blamp = [&](int32_t before, float t, float change) {
		constexpr float kSixth = 1.f / 6.f;
		const float u = 1.f - t;
		add(before, change * kSixth * t * t * t);
		add(before + 1, change * kSixth * u * u * u);
	};
	for (const Edge& edge : edges) {
		// Sized only once the block turns out to cross it, which at low notes most blocks don't
		BlockEdgeSize size{};
		bool sized = false;
		auto size_at = [&](int32_t k) {
			if (!sized) {
				size = BlockEdgeSize::measure<C>(coeffs, params, n, edge.phase);
				sized = true;
			}
			return size.at(k);
		};

		const Crossing first = crossing(previous, phase + increment, edge.phase);
		if (first.crossed) {
			const EdgeSize size0 = size_at(0);
			if (edge.kind == Edge::Kind::JUMP) {
				blep(-1, first.t, first.forward ? size0.jump : -size0.jump);
			}
			else {
				// The slope's change per sample is the same either way round: the step's size scales it
				blamp(-1, first.t, size0.slope_change * static_cast<float>(first.distance) * 0x1p-32f);
			}
		}
		for_each_crossing(n, phase, edge.phase, increment, per_increment, [&](int32_t k, uint32_t past) {
			if (k == 0) {
				return; // done above
			}
			const float t = std::min(static_cast<float>(past) * reciprocal, 1.f);
			const EdgeSize here = size_at(k);
			if (edge.kind == Edge::Kind::JUMP) {
				blep(k - 1, t, here.jump);
			}
			else {
				blamp(k - 1, t, here.slope_change * increment_cycles);
			}
		});
	}
}

template <OscillatorCore C>
void band_limit_ramp(float* out, int32_t n, uint32_t previous, uint32_t phase, uint32_t increment,
                     const typename C::Coeffs& coeffs, const ParamRamps& params, const EdgeList& edges) {
	band_limit_ramp_to<C>([out](int32_t sample, float value) { out[sample] += value; }, n, previous, phase, increment,
	                      coeffs, params, edges);
}

/// Passes 1 and 2 with a phase effect: φ′ into @p phases, then the naive wave read at it. @p out is sample 0
template <OscillatorCore C>
void render_warped(float* out, uint32_t* phases, int32_t n, uint32_t phase, uint32_t increment,
                   const uint32_t* phase_offset, const typename C::Coeffs coeffs, const ParamRamps& ramps) {
	auto params = ramps.cursor();
	auto ramp = Argon<uint32_t>{phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment);
	const Argon<uint32_t> step{increment * 4};
	for (int32_t i = 0; i < n; i += 4) {
		(ramp + Argon<uint32_t>::Load(phase_offset + i)).StoreTo(phases + i);
		ramp = ramp + step;
	}
	for (int32_t i = 0; i < n; i += 4) {
		C::evaluate(coeffs, params.lanes(Argon<uint32_t>::Load(phases + i))).StoreTo(out + i);
		params.advance();
	}
}

/// Pass 2 at read phases already in @p phases. @p out is sample 0
template <OscillatorCore C>
void render_stored(float* out, const uint32_t* phases, int32_t n, const typename C::Coeffs coeffs,
                   const ParamRamps& ramps) {
	auto params = ramps.cursor();
	for (int32_t i = 0; i < n; i += 4) {
		C::evaluate(coeffs, params.lanes(Argon<uint32_t>::Load(phases + i))).StoreTo(out + i);
		params.advance();
	}
}

/// Pass 1 with sync: the running phase into @p phases, each reset restarting it from 0 part way into its sample's step
/// (a sample after a reset `fraction` of a sample late is read that far past 0). Each stretch between resets is a
/// plain ramp, written 4 at a time; only its last few samples go one by one.
/// @param phase The phase before the block
/// @return The phase after the block
inline uint32_t ramp_with_resets(uint32_t* phases, int32_t n, uint32_t phase, uint32_t increment,
                                 std::span<const Reset> resets) {
	const Argon<uint32_t> iota = Argon<uint32_t>::Iota(1);
	const Argon<uint32_t> step{increment * 4};
	// Samples from..to−1 continue the ramp from `phase` (the phase before sample `from`)
	auto stretch = [&](int32_t from, int32_t to) {
		Argon<uint32_t> ramp = Argon<uint32_t>{phase}.MultiplyAdd(iota, increment);
		int32_t k = from;
		for (; k + 4 <= to; k += 4) {
			ramp.StoreTo(phases + k);
			ramp = ramp + step;
		}
		for (; k < to; k++) {
			phases[k] = phase + (increment * static_cast<uint32_t>(k - from + 1));
		}
		phase += increment * static_cast<uint32_t>(to - from);
	};
	int32_t from = 0;
	for (size_t r = 0; r < resets.size();) {
		const int32_t sample = resets[r].sample;
		// Two in the same step (two warpers): the restart nearest the sample is the one that sticks
		float fraction = resets[r].fraction;
		for (r++; r < resets.size() && resets[r].sample == sample; r++) {
			fraction = std::min(fraction, resets[r].fraction);
		}
		stretch(from, sample);
		// As if the phase before this sample were that far below 0
		phase = static_cast<uint32_t>(fraction * static_cast<float>(increment)) - increment;
		from = sample;
	}
	stretch(from, n);
	return phase;
}

/// Pass 3 for sync: each reset's jump, the core's value where it restarted less where it had got to, as a polyBLEP.
/// Measured at the reset's sample's params, so the core needn't know it was synced. @p out is sample 0, out[−1] the
/// held sample
template <OscillatorCore C>
void band_limit_resets(float* out, const uint32_t* phases, uint32_t previous, uint32_t increment,
                       std::span<const Reset> resets, const typename C::Coeffs& coeffs, const ParamRamps& params) {
	for (const Reset& reset : resets) {
		const uint32_t before = reset.sample > 0 ? phases[reset.sample - 1] : previous;
		const auto into = static_cast<uint32_t>(reset.fraction * static_cast<float>(increment));
		const uint32_t got_to = before + (increment - into);    // where it was when it restarted
		const uint32_t restarted = phases[reset.sample] - into; // where it restarted (0, plus any FM)
		Argon<float> v = C::evaluate(coeffs, params.lanes_at(Argon<uint32_t>{got_to, restarted, 0u, 0u}, reset.sample));
		add_blep(out + reset.sample - 1, reset.fraction, v.GetLane<1>() - v.GetLane<0>());
	}
}

/// A ramp across a block with every lane at the same sample's value, for the serial feedback loop
class SplatRamp {
public:
	/// @param per_n 1 / the block's length
	SplatRamp(BlockParams::Ramp ramp, float per_n)
	    : step_{(ramp.end - ramp.start) * per_n}, value_{Argon<float>{ramp.start} + step_} {}
	[[nodiscard]] Argon<float> value() const { return value_; } ///< This sample's value, in every lane
	void advance() { value_ = value_ + step_; }

private:
	Argon<float> step_;
	Argon<float> value_;
};

/// Passes 1 and 2 with feedback: each sample's φ′ is offset by the feedback amount times the mean of the last two
/// samples (which keeps it from hunting at high amounts), hard clipped to ±kFeedbackClip cycles. φ′ goes into
/// @p phases for the band limiting as on the warped path. @p out is sample 0.
///
/// Each sample needs the one before, so this is serial. It still runs entirely in NEON: every lane carries the same
/// sample, and the loads and stores go straight between memory and NEON. On the A9 a move from NEON to the core
/// registers stalls for about 20 cycles, which a scalar loop would pay every sample.
template <OscillatorCore C, bool kOffsets>
void render_fed_back(float* out, uint32_t* phases, int32_t n, uint32_t phase, uint32_t increment,
                     const uint32_t* phase_offset, BlockParams::Ramp feedback, const typename C::Coeffs coeffs,
                     const BlockParams& params, float per_n, const std::array<float, 5>& history) {
	SplatRamp amount{feedback, per_n};
	SplatRamp timbre{params.timbre, per_n};
	SplatRamp colour{params.colour, per_n};
	SplatRamp shape{params.shape, per_n};
	const Argon<uint32_t> step{increment};
	const Argon<float> clip{kFeedbackClip};
	const Argon<float> half{0.5f};
	Argon<uint32_t> running{phase};
	Argon<float> last1 = Argon<float>::LoadCopy(&history[4]);
	Argon<float> last2 = Argon<float>::LoadCopy(&history[3]);
	for (int32_t i = 0; i < n; i++) {
		running = running + step;
		const Argon<float> offset = (amount.value() * half * (last1 + last2)).Max(-clip).Min(clip); // cycles
		Argon<uint32_t> read = running + offset.ConvertTo<int32_t, 32>().As<uint32_t>();
		if constexpr (kOffsets) {
			read = read + Argon<uint32_t>::LoadCopy(phase_offset + i);
		}
		read.StoreLaneTo<0>(phases + i);
		Argon<float> value = C::evaluate(
		    coeffs, Lanes{.phase = read, .timbre = timbre.value(), .colour = colour.value(), .shape = shape.value()});
		value.StoreLaneTo<0>(out + i);
		last2 = last1;
		last1 = value;
		amount.advance();
		timbre.advance();
		colour.advance();
		shape.advance();
	}
}

/// render_fed_back(), but each sample's feedback is the mean of the samples 4 and 5 back. Then the 4 samples of a
/// vector don't depend on each other, so it runs 4 at a time like the warped path. All four lanes lag the same, so it
/// adds no tone at a quarter of the sample rate; what changes is the feedback's timing, 3 samples later than EXACT
template <OscillatorCore C, bool kOffsets>
void render_fed_back_lagged(float* out, uint32_t* phases, int32_t n, uint32_t phase, uint32_t increment,
                            const uint32_t* phase_offset, BlockParams::Ramp feedback, const typename C::Coeffs coeffs,
                            const ParamRamps& ramps, const std::array<float, 5>& history) {
	auto params = ramps.cursor();
	auto amount = ParamRamp{feedback, ramps.per_n()}.cursor();
	auto ramp = Argon<uint32_t>{phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment);
	const Argon<uint32_t> step{increment * 4};
	const Argon<float> clip{kFeedbackClip};
	const Argon<float> half{0.5f};
	// For samples i to i + 3: four back is the last vector, five back is lane 3 of the one before it, then that one
	Argon<float> four_back = Argon<float>::Load(history.data() + 1); // y[i−4], …, y[i−1]
	Argon<float> eight_back{history[0]};                             // lane 3 is y[i−5]
	for (int32_t i = 0; i < n; i += 4) {
		const Argon<float> five_back = eight_back.Extract<3>(four_back); // y[i−5], …, y[i−2]
		const Argon<float> mean = (four_back + five_back) * half;
		const Argon<float> offset = (amount.lanes() * mean).Max(-clip).Min(clip); // cycles
		Argon<uint32_t> read = ramp + offset.ConvertTo<int32_t, 32>().As<uint32_t>();
		if constexpr (kOffsets) {
			read = read + Argon<uint32_t>::Load(phase_offset + i);
		}
		read.StoreTo(phases + i);
		const Argon<float> value = C::evaluate(coeffs, params.lanes(read));
		value.StoreTo(out + i);
		eight_back = four_back;
		four_back = value;
		ramp = ramp + step;
		amount.advance();
		params.advance();
	}
}

/// @p history moved on by the block @p out of @p n samples: the last five of the two, oldest first
inline void remember(std::array<float, 5>& history, const float* out, int32_t n) {
	if (n >= 5) { // nearly always: just the block's last five
		// As a vector and one more: std::copy_n of 5 floats compiles to a call to memmove
		Argon<float>::Load(out + n - 5).StoreTo(history.data());
		history[4] = out[n - 1];
		return;
	}
	std::array<float, 5> next{};
	for (int32_t j = 0; j < 5; j++) {
		const int32_t at = n - 5 + j;
		next[j] = at >= 0 ? out[at] : history[5 + at];
	}
	history = next;
}

/// Passes 1 and 2 with feedback, on @p path, with or without phase offsets; then the history moved on
template <OscillatorCore C>
void render_with_feedback(FeedbackPath path, float* out, uint32_t* phases, int32_t n, uint32_t increment,
                          const uint32_t* offsets, BlockParams::Ramp feedback, const typename C::Coeffs& coeffs,
                          const BlockParams& params, const ParamRamps& ramps, UnitState& state) {
	auto render = [&]<bool kOffsets>() {
		if (path == FeedbackPath::LAGGED) {
			render_fed_back_lagged<C, kOffsets>(out, phases, n, state.phase, increment, offsets, feedback, coeffs,
			                                    ramps, state.history);
		}
		else {
			render_fed_back<C, kOffsets>(out, phases, n, state.phase, increment, offsets, feedback, coeffs, params,
			                             ramps.per_n(), state.history);
		}
	};
	if (offsets != nullptr) {
		render.template operator()<true>();
	}
	else {
		render.template operator()<false>();
	}
	remember(state.history, out, n); // before the band limiting, as the loops fed back the naive samples
}

/// Pass 3 on a stored φ′, for one edge: each sample's step φ′[i−1] → φ′[i] tested for a crossing, 4 at a time and
/// without branches. The edge's size is measured once for the block (BlockEdgeSize) and ramped across it, so the core
/// is never evaluated in the loop. @p out is sample 0, and out[−1] the held sample.
/// @param skips Null, or for each sample all ones if its step is a sync's restart (no crossing: band_limit_resets()
/// corrects it), else 0
template <OscillatorCore C, Edge::Kind kKind>
void band_limit_stored_edge(float* out, const uint32_t* phases, int32_t n, uint32_t previous,
                            const typename C::Coeffs& coeffs, const ParamRamps& params, uint32_t edge,
                            const uint32_t* skips = nullptr) {
	const BlockEdgeSize block = BlockEdgeSize::measure<C>(coeffs, params, n, edge);
	// The size in every lane, ramped: the jump for a JUMP, the slope's change per cycle for a CORNER
	const float start = kKind == Edge::Kind::JUMP ? block.start.jump : block.start.slope_change;
	const float per_sample = kKind == Edge::Kind::JUMP ? block.per_sample.jump : block.per_sample.slope_change;
	Argon<float> size = Argon<float>{start}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, per_sample);
	const Argon<float> size_step{per_sample * 4.f};

	const Argon<uint32_t> at_edge{edge};
	const Argon<float> zero{0.f};
	Argon<uint32_t> last{previous};

	// One vector's corrections: those for its own samples, and those for the sample before each (lanes 0–3 land on
	// samples i − 1 to i + 2)
	auto corrections = [&](int32_t i, Argon<float>& here, Argon<float>& earlier) {
		const auto now = Argon<uint32_t>::Load(phases + i);
		const Argon<uint32_t> prev = last.Extract<3>(now); // {φ′[i−1], φ′[i], φ′[i+1], φ′[i+2]}
		const Argon<int32_t> step = (now - prev).As<int32_t>();
		const auto forward = step > Argon<int32_t>{0};
		const Argon<uint32_t> distance = step.Absolute().As<uint32_t>();

		// As crossing(), for 4 steps at once
		const Argon<uint32_t> gate = forward.Select(now - at_edge, prev - at_edge);
		const Argon<uint32_t> past = forward.Select(now - at_edge, at_edge - now);
		using Mask = decltype(gate < distance);
		auto crossed = (gate < distance) & Mask{Argon<int32_t>::Iota(i) < Argon<int32_t>{n}};
		if (skips != nullptr) {
			crossed = crossed & Mask{Argon<uint32_t>::Load(skips + i) == Argon<uint32_t>{0u}};
		}
		const Argon<float> t =
		    (past.ConvertTo<float>() * distance.ConvertTo<float>().ReciprocalEstimateRefine(1)).Min(Argon<float>{1.f});
		const Argon<float> u = Argon<float>{1.f} - t;

		if constexpr (kKind == Edge::Kind::JUMP) {
			// Going backwards the sample before the crossing has the value after the edge
			const Argon<float> jump = forward.Select(size, size.Negate());
			here = (jump * u * u) * Argon<float>{-0.5f};
			earlier = (jump * t * t) * Argon<float>{0.5f};
		}
		else {
			// The slope's change per sample is the same either way round: the step's size scales it
			const Argon<float> change = size * (distance.ConvertTo<float>() * Argon<float>{0x1p-32f});
			constexpr float kSixth = 1.f / 6.f;
			here = (change * u * u * u) * Argon<float>{kSixth};
			earlier = (change * t * t * t) * Argon<float>{kSixth};
		}
		here = crossed.Select(here, zero);
		earlier = crossed.Select(earlier, zero);
		last = now;
		size = size + size_step;
	};

	// The first vector's lane 0 lands on the held sample, out[−1]: once a block, so done on its own
	Argon<float> here;
	Argon<float> earlier;
	corrections(0, here, earlier);
	out[-1] += earlier.GetLane<0>();
	// Each vector is stored one step late, once the next one's lane 0 (which lands on its last sample) is added in
	Argon<float> pending = Argon<float>::Load(out) + here + earlier.Extract<1>(zero);
	for (int32_t i = 4; i < n; i += 4) {
		corrections(i, here, earlier);
		(pending + zero.Extract<1>(earlier)).StoreTo(out + i - 4); // {0, 0, 0, earlier[0]}
		pending = Argon<float>::Load(out + i) + here + earlier.Extract<1>(zero);
	}
	pending.StoreTo(out + ((n - 1) & ~3));
}

} // namespace driver_internal

/// Render one block of the core @p C, read at its phase plus @p effects' phase effects and its own @p feedback, band
/// limited if @p band_limit. One sample late: the block's output is the sample held from the last block and the first
/// n − 1 of this one, and this one's last is held for the next.
/// @param work Working memory: room for n rounded up to 4, plus 1
/// @param n The block's length
/// @param increment The per-sample phase increment, UQ32, below 2^31 (Nyquist)
/// @param feedback How many cycles of phase each unit of output adds to the next sample's read phase, ramped across the
/// block. 0 for none
/// @param feedback_path How the feedback is worked out, if there is any
/// @param phase_scratch Room for the block's read phases, n rounded up to 4
/// @param per_n 1 / @p n, if the caller has it (it's shared by every unit of a part); otherwise 0
/// @param track If not null, where the block's samples were read, for a warp that needs it (valid until
/// @p phase_scratch is next written)
/// @return The block's n output samples, float ±1: the start of @p work
///
/// While synced (@p effects has resets) its own feedback is left out: the restarts are the point.
template <OscillatorCore C>
std::span<const float> render_unit(std::span<float> work, int32_t n, uint32_t increment, const BlockParams& params,
                                   BlockParams::Ramp feedback, FeedbackPath feedback_path, const Effects& effects,
                                   bool band_limit, UnitState& state, std::span<uint32_t> phase_scratch,
                                   float per_n = 0.f, UnitTrack* track = nullptr) {
	using namespace driver_internal;
	if (n == 0) {
		return {};
	}
	// A silent core (a sync warper's) is only its phase: with nothing warping it, just move that on
	if constexpr (requires { C::kSilent; }) {
		if (effects.phase_offset.empty() && effects.resets.empty()) {
			if (track != nullptr) {
				*track = {.phases = nullptr, .before = state.read_phase, .start = state.phase, .increment = increment};
			}
			state.phase += increment * static_cast<uint32_t>(n);
			state.read_phase = state.phase;
			// Silent, so nothing held and nothing to feed back: a different warp taking over this state (sync turned
			// to FM) starts from silence, not from whatever it held before the sync
			state.held = 0.f;
			state.history = {};
			return work.first(static_cast<size_t>(n)); // its samples aren't written: nothing reads them
		}
	}
	const typename C::Coeffs coeffs = C::coeffs(params);
	const ParamRamps ramps{params, per_n != 0.f ? per_n : 1.f / static_cast<float>(n)};
	work[0] = state.held;
	float* samples = work.data() + 1; // sample 0; samples[−1] is the held one
	const bool synced = !effects.resets.empty();
	const bool fed_back = !synced && !feedback.is_zero();
	const uint32_t previous = state.read_phase;
	uint32_t next_phase = state.phase + (increment * static_cast<uint32_t>(n));

	if (!fed_back && !synced && effects.phase_offset.empty()) {
		render_ramp<C>(samples, n, state.phase, increment, coeffs, ramps);
		if constexpr (!kSmoothCore<C>) {
			if (band_limit) {
				band_limit_ramp<C>(samples, n, state.read_phase, state.phase, increment, coeffs, ramps,
				                   C::edges(coeffs));
			}
		}
		state.read_phase = next_phase;
		if (track != nullptr) {
			*track = {.phases = nullptr, .before = previous, .start = state.phase, .increment = increment};
		}
	}
	else {
		uint32_t* phases = phase_scratch.data();
		const uint32_t* offsets = effects.phase_offset.empty() ? nullptr : effects.phase_offset.data();
		alignas(16) std::array<uint32_t, kMaxBlock> skips; // only while synced
		if (synced) {
			next_phase = ramp_with_resets(phases, n, state.phase, increment, effects.resets);
			for (int32_t i = 0; offsets != nullptr && i < n; i += 4) {
				(Argon<uint32_t>::Load(phases + i) + Argon<uint32_t>::Load(offsets + i)).StoreTo(phases + i);
			}
			render_stored<C>(samples, phases, n, coeffs, ramps);
			if (band_limit) {
				std::fill_n(skips.begin(), (n + 3) & ~3, 0u);
				for (const Reset& reset : effects.resets) {
					skips[reset.sample] = ~0u;
				}
			}
		}
		else if (fed_back) {
			render_with_feedback<C>(feedback_path, samples, phases, n, increment, offsets, feedback, coeffs, params,
			                        ramps, state);
		}
		else {
			render_warped<C>(samples, phases, n, state.phase, increment, offsets, coeffs, ramps);
		}
		if (band_limit) {
			const uint32_t* skip = synced ? skips.data() : nullptr;
			if constexpr (!kSmoothCore<C>) {
				for (const Edge& edge : C::edges(coeffs)) {
					if (edge.kind == Edge::Kind::JUMP) {
						band_limit_stored_edge<C, Edge::Kind::JUMP>(samples, phases, n, state.read_phase, coeffs, ramps,
						                                            edge.phase, skip);
					}
					else {
						band_limit_stored_edge<C, Edge::Kind::CORNER>(samples, phases, n, state.read_phase, coeffs,
						                                              ramps, edge.phase, skip);
					}
				}
			}
			if (synced) {
				band_limit_resets<C>(samples, phases, state.read_phase, increment, effects.resets, coeffs, ramps);
			}
		}
		state.read_phase = phases[n - 1];
		if (track != nullptr) {
			*track = {.phases = phases, .before = previous, .start = state.phase, .increment = increment};
		}
	}
	if (!fed_back) {
		// So feedback turned on mid-note starts from what was heard
		remember(state.history, samples, n);
	}
	state.phase = next_phase;
	state.held = samples[n - 1];
	return work.first(static_cast<size_t>(n));
}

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

/// Where a block leaves a unit's phases (UnitState): where its last sample was read, and its running phase
struct PhaseEnd {
	uint32_t read_phase;
	uint32_t phase;
};

/// A unit rendered a vector at a time, one sample late, so that a loop can render two units at once: the FM warper's
/// sine straight into its target's phase as both render (part.cpp's fused warpers). Each next() is the next 4 output
/// samples, the held one first. No effects but where its phase is read, no feedback, no band limiting: the caller
/// corrects what it needs to. finish() moves the unit on once the block's done.
/// @tparam kTight For a loop short of vector registers: the ramp's step broadcast each pass (splat_here()), not held
template <OscillatorCore C, bool kTight = false>
class UnitStream {
public:
	UnitStream(uint32_t increment, const BlockParams& params, float per_n, const UnitState& state)
	    : coeffs_{C::coeffs(params)}, cursor_{driver_internal::ParamRamps{params, per_n}.cursor()},
	      ramp_{Argon<uint32_t>{state.phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment)}, step_{increment * 4},
	      step_scalar_{increment * 4}, increment_{increment}, before_{before_block(state)}, earlier_{before_} {}

	/// Its own ramp for the next 4 samples: where they're read with nothing warping it
	[[nodiscard]] Argon<uint32_t> ramp() const { return ramp_; }

	/// The next 4 samples out, read on its own ramp: {the sample before, then the first 3 of the 4 rendered now}
	[[gnu::always_inline]] Argon<float> next() { return step(ramp_); }
	/// next(), read at @p read instead: its ramp() warped (a PhaseSource's read())
	[[gnu::always_inline]] Argon<float> next_at(Argon<uint32_t> read) { return step(read); }

	/// After @p n samples read as @p source said: moves @p state's history on, and its phases to where @p source
	/// leaves them. Returns the block's last sample, for the caller to hold once it's done with it
	template <class Source>
	float finish(int32_t n, const Source& source, UnitState& state) const {
		// The block's last sample and the history, from the last two vectors through memory: lanes picked at run time,
		// once a block. Not zeroed: it's all written
		alignas(16) std::array<float, 8> last;
		earlier_.StoreTo(last.data());
		before_.StoreTo(last.data() + 4);
		const int32_t real = 5 + ((n - 1) & 3); // `last` is real samples up to here, the block's end
		Argon<float>::Load(last.data() + real - 5).StoreTo(state.history.data()); // (std::copy_n would call memmove)
		state.history[4] = last[real - 1];
		const PhaseEnd end = source.end(n, state.phase + (increment_ * static_cast<uint32_t>(n)));
		state.read_phase = end.read_phase;
		state.phase = end.phase;
		return last[real - 1];
	}

private:
	/// The 4 samples before the block: the history's last 3, then the held one (lane 3, the sample before the next
	/// vector's). The held one rather than the history's last, which is that sample before its band limiting
	static Argon<float> before_block(const UnitState& state) {
		alignas(16) std::array<float, 4> past{state.history[2], state.history[3], state.history[4], state.held};
		return Argon<float>::Load(past.data());
	}

	[[gnu::always_inline]] Argon<float> step(Argon<uint32_t> read) {
		const Argon<float> now = C::evaluate(coeffs_, cursor_.lanes(read));
		const Argon<float> out = before_.Extract<3>(now); // {before[3], now[0], now[1], now[2]}
		earlier_ = before_;
		before_ = now;
		if constexpr (kTight) {
			ramp_ = ramp_ + splat_here(step_scalar_);
		}
		else {
			ramp_ = ramp_ + step_;
		}
		cursor_.advance();
		return out;
	}

	typename C::Coeffs coeffs_;
	driver_internal::ParamRamps::Cursor cursor_;
	Argon<uint32_t> ramp_;
	Argon<uint32_t> step_;
	uint32_t step_scalar_; ///< step_, for kTight
	uint32_t increment_;
	Argon<float> before_;
	Argon<float> earlier_; ///< The vector before before_, for the history
};

/// Where a unit's samples are read in stream_unit(), 4 at a time, its phase source:
///  - read(i, ramp): where samples i to i + 3 are read, given the unit's own ramp for them
///  - end(n, ramp_end): where the block leaves the unit (PhaseEnd), given where its own ramp ends
///  - kPlain: it's the ramp itself, which render_unit_into() band limits
///  - kTight: the loop's short of vector registers (UnitStream)
///  - kBandLimits: it band limits what it makes itself, with band_limit<C>() (as band_limit_ramp_to()). One that
///    doesn't, and isn't plain, goes unband limited: the caller takes render_unit() when it needs it
///
/// PlainRamp, StoredOffsets (a block of Effects::phase_offset), StreamedOffsets (offsets made as it renders, from
/// another unit: a fused FM warper), SyncedPhase (warps/sync.h: restarted where a master wraps, a fused sync warper).
struct PlainRamp {
	static constexpr bool kPlain = true;
	static constexpr bool kTight = false;
	static constexpr bool kBandLimits = false;
	static Argon<uint32_t> read(int32_t /*i*/, Argon<uint32_t> ramp) { return ramp; }
	static PhaseEnd end(int32_t /*n*/, uint32_t ramp_end) { return {.read_phase = ramp_end, .phase = ramp_end}; }
};
struct StoredOffsets {
	static constexpr bool kPlain = false;
	static constexpr bool kTight = false;
	static constexpr bool kBandLimits = false;
	const uint32_t* offsets;
	[[gnu::always_inline]] Argon<uint32_t> read(int32_t i, Argon<uint32_t> ramp) const {
		return ramp + Argon<uint32_t>::Load(offsets + i);
	}
	[[nodiscard]] PhaseEnd end(int32_t n, uint32_t ramp_end) const {
		return {.read_phase = ramp_end + offsets[n - 1], .phase = ramp_end};
	}
};

/// Offsets made as their target renders: unit @p Core (a warper's base shape) a vector at a time, through @p Modulate
/// (its warp's, turning samples into offsets). Neither's ever stored. finish() moves the unit on once its target's done
template <OscillatorCore Core, class Modulate>
struct StreamedOffsets {
	static constexpr bool kPlain = false;
	static constexpr bool kTight = true; ///< Two units in one loop
	static constexpr bool kBandLimits = false;
	UnitStream<Core, true> unit;
	Modulate modulate;
	Argon<uint32_t> latest; ///< The last vector of offsets, for end()

	[[gnu::always_inline]] Argon<uint32_t> read(int32_t /*i*/, Argon<uint32_t> ramp) {
		latest = modulate(unit.next());
		return ramp + latest;
	}
	[[nodiscard]] PhaseEnd end(int32_t n, uint32_t ramp_end) const {
		alignas(16) std::array<uint32_t, 4> lanes;
		latest.StoreTo(lanes.data());
		return {.read_phase = ramp_end + lanes[(n - 1) & 3], .phase = ramp_end};
	}
	/// Moves the unit (the warper) on, as its target's done
	void finish(int32_t n, UnitState& state) { state.held = unit.finish(n, PlainRamp{}, state); }
};

/// The one pass under render_unit_into() and the FM warper's streaming: renders @p C over a block one sample late
/// (UnitStream), read where @p source says, handing each vector of 4 output samples to @p consume(i, samples) as it's
/// made: the block's samples i to i + 3, the last vector whole (past n). Returns the block's last sample, for the
/// caller to hold.
template <OscillatorCore C, class Source, class Consume>
[[gnu::always_inline]] inline float stream_unit(int32_t n, uint32_t increment, const BlockParams& params, float per_n,
                                                Source& source, UnitState& state, Consume&& consume) {
	UnitStream<C, Source::kTight> unit{increment, params, per_n, state};
	for (int32_t i = 0; i < n; i += 4) {
		if constexpr (Source::kPlain) {
			consume(i, unit.next());
		}
		else {
			consume(i, unit.next_at(source.read(i, unit.ramp())));
		}
	}
	return unit.finish(n, source, state);
}

/// render_unit() for a unit read where a phase source says (stream_unit()) and with no feedback, written straight into
/// an output. One pass: each sample is rendered, scaled by @p gain and added to (or stored over) @p out as Q31, with
/// nothing in between. If @p band_limit and the source is the plain ramp or band limits itself, the corrections (a
/// couple a crossing) are then added to the output where they land, each at its sample's gain; one on the block's last
/// sample goes into the sample held for the next. (Other sources, offsets, go unband limited: the caller takes
/// render_unit()'s stored path when it needs them band limited.) Still one sample late, as render_unit(), so a unit can
/// move between this and render_unit() from one block to the next without a glitch.
/// @tparam kAdd Whether to add to @p out or overwrite it
/// @param out Room for n rounded up to 4: the block's last vector is written whole, past n with whatever's there
template <OscillatorCore C, bool kAdd, class Source>
void render_unit_into(int32_t* out, int32_t n, uint32_t increment, const BlockParams& params, float per_n,
                      OutputGain gain, bool band_limit, Source&& source, UnitState& state) {
	using S = std::remove_cvref_t<Source>;
	using namespace driver_internal;
	if (n == 0) {
		return;
	}
	const uint32_t previous = state.read_phase; // for the band limiting, which needs where the block started
	const uint32_t phase = state.phase;
	Argon<float> scale = gain.lanes();
	const float step = gain.per_sample * 4.f;
	const Argon<float> scale_step{step};
	auto to_out = [&](int32_t i, Argon<float> samples) {
		Argon<int32_t> q = (samples * scale).ConvertTo<int32_t>();
		if constexpr (kAdd) {
			q = q + Argon<int32_t>::Load(out + i);
		}
		q.StoreTo(out + i);
		if constexpr (S::kTight) {
			scale = scale + splat_here(step);
		}
		else {
			scale = scale + scale_step;
		}
	};
	float held = stream_unit<C>(n, increment, params, per_n, source, state, to_out);

	// (A smooth core has no edges of its own, but a source's restarts still make jumps in it)
	if constexpr ((S::kPlain && !kSmoothCore<C>) || S::kBandLimits) {
		if (band_limit) {
			const typename C::Coeffs coeffs = C::coeffs(params);
			const ParamRamps ramps{params, per_n};
			auto add = [&](int32_t sample, float value) {
				const int32_t at = sample + 1; // where it went out, one sample late
				if (at >= n) {
					held += value; // not out yet
					return;
				}
				out[at] += static_cast<int32_t>(value * gain.at(at));
			};
			if constexpr (S::kPlain) {
				band_limit_ramp_to<C>(add, n, previous, phase, increment, coeffs, ramps, C::edges(coeffs));
			}
			else {
				source.template band_limit<C>(add, n, previous, phase, increment, coeffs, ramps);
			}
		}
	}
	state.held = held;
}

} // namespace deluge::dsp::fixed::analog
