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
#include <utility>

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

/// How far around an edge the driver looks to measure a corner's slopes: 1/256 of a cycle
inline constexpr uint32_t kSlopeSpan = 1u << 24;
/// A slope measured over kSlopeSpan, per cycle
inline constexpr float kPerCycle = 4294967296.f / static_cast<float>(kSlopeSpan);

/// The size of the edge at @p phase, from evaluating the core around it
template <OscillatorCore C>
[[gnu::always_inline]] inline EdgeSize edge_size(const typename C::Coeffs& coeffs, const Lanes<>& at_params,
                                                 uint32_t phase) {
	// Just before the edge, at it (the value after), and a little way either side for the slopes
	Lanes<> around = at_params;
	around.phase = Argon<uint32_t>{phase - 1u, phase, phase - kSlopeSpan, phase + kSlopeSpan};
	Argon<float> v = C::evaluate(coeffs, around); // not const: Argon's GetLane needs it mutable
	const float before = v.GetLane<0>();
	const float after = v.GetLane<1>();
	const float left = v.GetLane<2>();
	const float right = v.GetLane<3>();
	return {.jump = after - before, .slope_change = ((right - after) - (before - left)) * kPerCycle};
}

/// An edge's size across a block: the core's own `edge_size(coeffs, edge)` if it has one (its sizes worked out from
/// its Coeffs), else measured by evaluating the core around it. Once either way, and only for an edge the block
/// crosses: a core reads only its Coeffs, the block's params taken once, so the size is the same all block. (Kept as a
/// start and a per-sample change, which is 0, for a core that one day ramps an edge within a block)
struct BlockEdgeSize {
	EdgeSize start;
	EdgeSize per_sample; ///< The change from one sample to the next

	template <OscillatorCore C>
	static BlockEdgeSize measure(const typename C::Coeffs& coeffs, const ParamRamps& params, int32_t /*n*/,
	                             const Edge& edge) {
		if constexpr (requires { C::edge_size(coeffs, edge); }) {
			return {.start = C::edge_size(coeffs, edge), .per_sample = {.jump = 0.f, .slope_change = 0.f}};
		}
		return {.start = edge_size<C>(coeffs, params.lanes_at(Argon<uint32_t>{0u}, -1), edge.phase),
		        .per_sample = {.jump = 0.f, .slope_change = 0.f}};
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
	auto phases = Argon<uint32_t>{phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment);
	const Argon<uint32_t> step{increment * 4};
	for (int32_t i = 0; i < n; i += 4) {
		C::evaluate(coeffs, ramps.lanes(phases, i)).StoreTo(out + i);
		phases = phases + step;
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
				size = BlockEdgeSize::measure<C>(coeffs, params, n, edge);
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
	auto ramp = Argon<uint32_t>{phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment);
	const Argon<uint32_t> step{increment * 4};
	for (int32_t i = 0; i < n; i += 4) {
		(ramp + Argon<uint32_t>::Load(phase_offset + i)).StoreTo(phases + i);
		ramp = ramp + step;
	}
	for (int32_t i = 0; i < n; i += 4) {
		C::evaluate(coeffs, ramps.lanes(Argon<uint32_t>::Load(phases + i), i)).StoreTo(out + i);
	}
}

/// Pass 2 at read phases already in @p phases. @p out is sample 0
template <OscillatorCore C>
void render_stored(float* out, const uint32_t* phases, int32_t n, const typename C::Coeffs coeffs,
                   const ParamRamps& ramps) {
	for (int32_t i = 0; i < n; i += 4) {
		C::evaluate(coeffs, ramps.lanes(Argon<uint32_t>::Load(phases + i), i)).StoreTo(out + i);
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
                     const ParamRamps& ramps, const std::array<float, 5>& history) {
	SplatRamp amount{feedback, ramps.per_n()};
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
		Argon<float> value = C::evaluate(coeffs, ramps.lanes_at(read, i)); // (every lane is sample i)
		value.StoreLaneTo<0>(out + i);
		last2 = last1;
		last1 = value;
		amount.advance();
	}
}

/// render_fed_back(), but each sample's feedback is the mean of the samples 4 and 5 back. Then the 4 samples of a
/// vector don't depend on each other, so it runs 4 at a time like the warped path. All four lanes lag the same, so it
/// adds no tone at a quarter of the sample rate; what changes is the feedback's timing, 3 samples later than EXACT
template <OscillatorCore C, bool kOffsets>
void render_fed_back_lagged(float* out, uint32_t* phases, int32_t n, uint32_t phase, uint32_t increment,
                            const uint32_t* phase_offset, BlockParams::Ramp feedback, const typename C::Coeffs coeffs,
                            const ParamRamps& ramps, const std::array<float, 5>& history) {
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
		const Argon<float> value = C::evaluate(coeffs, ramps.lanes(read, i));
		value.StoreTo(out + i);
		eight_back = four_back;
		four_back = value;
		ramp = ramp + step;
		amount.advance();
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
			render_fed_back<C, kOffsets>(out, phases, n, state.phase, increment, offsets, feedback, coeffs, ramps,
			                             state.history);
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
                            const typename C::Coeffs& coeffs, const ParamRamps& params, const Edge& edge,
                            const uint32_t* skips = nullptr) {
	const BlockEdgeSize block = BlockEdgeSize::measure<C>(coeffs, params, n, edge);
	// The size in every lane, ramped: the jump for a JUMP, the slope's change per cycle for a CORNER
	const float start = kKind == Edge::Kind::JUMP ? block.start.jump : block.start.slope_change;
	const float per_sample = kKind == Edge::Kind::JUMP ? block.per_sample.jump : block.per_sample.slope_change;
	Argon<float> size = Argon<float>{start}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, per_sample);
	const Argon<float> size_step{per_sample * 4.f};

	const Argon<uint32_t> at_edge{edge.phase};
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

/// One step's correction for @p edge, if the step into sample @p k (from @p before to @p now) crosses it, handed to
/// @p add(sample, value) as band_limit_ramp_to() does: tested and worked out as band_limit_stored_edge() does, so
/// the two agree to rounding. The edge's size is measured the first time it's needed (@p size, @p sized)
template <OscillatorCore C, class Sink>
[[gnu::always_inline]] inline void correct_step(Sink&& add, int32_t k, uint32_t before, uint32_t now, const Edge& edge,
                                                BlockEdgeSize& size, bool& sized, const typename C::Coeffs& coeffs,
                                                const ParamRamps& ramps, int32_t n) {
	// Forward the edge is crossed if it's in (before, now], backward (now, before]
	const auto step = static_cast<int32_t>(now - before);
	const bool is_forward = step > 0;
	const uint32_t distance = is_forward ? static_cast<uint32_t>(step) : 0u - static_cast<uint32_t>(step);
	const uint32_t gate = is_forward ? now - edge.phase : before - edge.phase;
	if (gate >= distance) {
		return;
	}
	if (!sized) {
		size = BlockEdgeSize::measure<C>(coeffs, ramps, n, edge);
		sized = true;
	}
	const uint32_t past = is_forward ? now - edge.phase : edge.phase - now;
	// The fraction as band_limit_stored_edge() works it out (a refined reciprocal, not a divide)
	Argon<float> per_distance = Argon<float>{static_cast<float>(distance)}.ReciprocalEstimateRefine(1);
	const float t = std::min(static_cast<float>(past) * per_distance.GetLane<0>(), 1.f);
	const float u = 1.f - t;
	const EdgeSize here = size.at(k);
	if (edge.kind == Edge::Kind::JUMP) {
		// Going backwards the sample before the crossing has the value after the edge
		const float jump = is_forward ? here.jump : -here.jump;
		add(k - 1, 0.5f * jump * t * t);
		add(k, -0.5f * jump * u * u);
	}
	else {
		// The slope's change per sample is the same either way round: the step's size scales it
		constexpr float kSixth = 1.f / 6.f;
		const float change = here.slope_change * static_cast<float>(distance) * 0x1p-32f;
		add(k - 1, change * kSixth * t * t * t);
		add(k, change * kSixth * u * u * u);
	}
}

/// Pass 3 for a unit read at phases that move smoothly (a fused FM carrier: its read phase is its ramp plus a sine's
/// offsets), each sample's corrections handed to @p add(sample, value) as band_limit_ramp_to() does. Sample k was read
/// at @p phases[k], the one before the block at @p previous, and each step from sample 1 on is within
/// @p increment ± @p slew.
///
/// It finds exactly the crossings band_limit_stored_edge() finds (each step tested the same way), but doesn't test
/// every step: from where the phase is, the edge ahead can't be reached sooner than its distance over the fastest the
/// phase moves forward, nor the edge behind sooner than its distance over the fastest it moves back. So it jumps
/// those steps, and looks closely only near a crossing: a few looks per crossing rather than every sample, every edge.
/// (With a loose bound, deep FM, the jumps shrink toward a step at a time: never wrong, only slower.)
///
/// The steps into samples 0 and 1 are always tested: sample 0's offset is the warper's held sample, which needn't
/// follow on from where the phase was (a note's first block, or a warper that wasn't on last block) nor lead on to
/// sample 1's within the bound.
template <OscillatorCore C, class Sink>
void band_limit_smooth(Sink&& add, int32_t n, uint32_t previous, const uint32_t* phases, uint32_t increment,
                       uint32_t slew, const typename C::Coeffs& coeffs, const ParamRamps& ramps) {
	// The fastest the phase moves each way in a step. Past half a cycle a step's direction is ambiguous (the test reads
	// it the shorter way), so then every step is tested, as the stored path does
	const int64_t forward = int64_t{increment} + int64_t{slew};
	const int64_t backward = int64_t{slew} - int64_t{increment}; // above 0 if it can run backwards
	const bool jumps = forward < (int64_t{1} << 31);
	// Steps per unit of phase each way, UQ32 (2^32 / speed), a little under, so a jump never reaches the edge. Integer:
	// each look works out its jump with a multiply, never a float turned into a count, which stalls the A9 (a value
	// moving from the VFP registers to the core ones). Both worked out together, by a refined reciprocal estimate (two
	// VFP divides cost more than the rest of the setup): its error, under 1e−6, is well inside the 0.999. The speeds
	// converted from 32 bits (a 64-bit one is a library call): only one under 2^31 is used
	const auto speed32 = [](int64_t speed) {
		return static_cast<float>(static_cast<uint32_t>(std::clamp<int64_t>(speed, 1, 0xFFFFFFFF)));
	};
	const Argon<float> speeds{speed32(forward), speed32(backward), 1.f, 1.f};
	Argon<uint32_t> pers = // (not const: GetLane() needs it so)
	    (speeds.ReciprocalEstimateRefine(2) * (0.999f * 0x1p32f))
	        .Min(Argon<float>{0x1p32f - 256.f})
	        .ConvertTo<uint32_t>();
	const uint32_t per_forward = pers.GetLane<0>();
	const uint32_t per_backward = backward > 0 ? pers.GetLane<1>() : 0u;
	auto steps_for = [](uint32_t distance, uint32_t per_step) {
		return static_cast<uint32_t>((static_cast<uint64_t>(distance) * per_step) >> 32);
	};

	for (const Edge& edge : C::edges(coeffs)) {
		BlockEdgeSize size{};
		bool sized = false;
		uint32_t before = previous; // where sample k − 1 was read
		int32_t k = 0;
		while (k < n) {
			const uint32_t now = phases[k];
			correct_step<C>(add, k, before, now, edge, size, sized, coeffs, ramps, n);
			before = now;
			k++;
			if (!jumps || k < 2) {
				continue;
			}
			// How many more steps can't cross: the edge ahead is `ahead` away (a whole cycle if the phase is on it),
			// and crossing back past the edge behind takes moving `behind` + 1
			const uint32_t ahead = edge.phase - before;
			const uint32_t behind = before - edge.phase;
			uint32_t clear = steps_for(ahead == 0 ? ~0u : ahead, per_forward);
			if (backward > 0) {
				clear = std::min(clear, steps_for(behind, per_backward));
			}
			const auto skip = static_cast<int32_t>(std::min(clear, static_cast<uint32_t>(n)));
			if (skip > 0) {
				k += skip;
				if (k < n) {
					before = phases[k - 1];
				}
			}
		}
	}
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
						                                            edge, skip);
					}
					else {
						band_limit_stored_edge<C, Edge::Kind::CORNER>(samples, phases, n, state.read_phase, coeffs,
						                                              ramps, edge, skip);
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
	// The output effects, after the band limiting (and after the history and the held sample, which are the core's
	// own: the held one gets the next block's multiplier, as it goes out then)
	if (!effects.output_multiply.empty()) {
		const float* multipliers = effects.output_multiply.data();
		for (int32_t i = 0; i < n; i += 4) {
			(Argon<float>::Load(work.data() + i) * Argon<float>::Load(multipliers + i)).StoreTo(work.data() + i);
		}
	}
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

/// A unit rendered a vector at a time, one sample late: next() renders the next 4 or 8 output samples, the held one
/// first, and finish() moves the unit on once the block's done. So a loop can render two units at once, the FM
/// warper's sine straight into its target's phase as both render (part.cpp's fused warpers). No effects but where its
/// phase is read (a phase source), no feedback, no band limiting: the caller corrects what it needs to.
/// @tparam kTight For a loop short of vector registers: the ramp's step broadcast each pass (splat_here()), not held
///
/// It keeps the core's Coeffs by reference, not a copy: the caller works them out once a block and keeps them for as
/// long as the stream. A copy made the stream as big as the core's Coeffs, and past a size GCC won't split an object
/// into registers, so then every member the loop updates (the ramp, the last vectors) went to the stack every pass
/// @tparam kFed Whether its own output feeds back into where it's read, as render_fed_back_lagged() works it out (the
/// same arithmetic, in the same order, so the two agree exactly): each sample offset by the feedback amount times the
/// mean of the outputs 4 and 5 back, clipped to ±kFeedbackClip. Read on its own ramp only. Then 8 samples are two 4s in
/// turn, the second reading the first's outputs: the loop's other unit (a fused warper's target) fills the wait
template <OscillatorCore C, bool kTight = false, bool kFed = false>
class UnitStream {
public:
	/// @param feedback With kFed: how many cycles of phase each unit of output adds 4 and 5 samples later, ramped
	UnitStream(const typename C::Coeffs& coeffs, uint32_t increment, const BlockParams& params, float per_n,
	           const UnitState& state, BlockParams::Ramp feedback = {.start = 0.f, .end = 0.f})
	    : coeffs_{coeffs}, ramps_{params, per_n},
	      ramp_{Argon<uint32_t>{state.phase}.MultiplyAdd(Argon<uint32_t>::Iota(1), increment)}, step_{increment * 4},
	      step_scalar_{increment * 4}, increment_{increment}, before_{before_block(state)}, earlier_{before_},
	      last_read_{0u}, fed_{fed_from(feedback, per_n, state)} {}

	/// The block's samples i to i + 3 (@p V Vec4<float>) or i + 7 (Vec8<float>) out, read where @p source says: the
	/// sample before, then all but the last of those rendered now (one sample late)
	template <class V, class Source>
	[[gnu::always_inline]] V next(int32_t i, Source& source) {
		using Phases = UintOf<V>;
		if constexpr (kFed) {
			static_assert(Source::kPlain, "fed back on its own ramp only");
			if constexpr (std::is_same_v<V, Vec4<float>>) {
				const Phases read = fed_read(ramp_);
				const V now = evaluate<V>(read, i);
				fed_on(now);
				return emit(read, now);
			}
			else {
				const Argon<uint32_t> first = fed_read(ramp_);
				const Argon<float> first_now = evaluate<Vec4<float>>(first, i);
				fed_on(first_now);
				const Argon<uint32_t> second = fed_read(ramp_ + step_here());
				const Argon<float> second_now = evaluate<Vec4<float>>(second, i + 4);
				fed_on(second_now);
				return emit(Phases{first, second}, V{first_now, second_now});
			}
		}
		Phases read = ramp<Phases>();
		if constexpr (!Source::kPlain) {
			source.read(i, read);
		}
		return emit(read, evaluate<V>(read, i));
	}
	/// next(), read on its own ramp
	template <class V>
	[[gnu::always_inline]] V next(int32_t i);

private:
	/// The pass's output, from the samples @p now rendered where @p read says: the sample before, then all but the
	/// last of these (one sample late). And the stream moved on
	template <class V>
	[[gnu::always_inline]] V emit(UintOf<V> read, V now) {
		if constexpr (std::is_same_v<V, Vec4<float>>) {
			const V out = before_.Extract<3>(now); // {before[3], now[0], now[1], now[2]}
			earlier_ = before_;
			before_ = now;
			last_read_ = read;
			advance(1);
			return out;
		}
		else {
			const V out{before_.Extract<3>(now.a), now.a.template Extract<3>(now.b)};
			earlier_ = now.a;
			before_ = now.b;
			last_read_ = read.b;
			advance(2);
			return out;
		}
	}

	/// With kFed: where 4 samples on @p ramp are read, the feedback added (as render_fed_back_lagged())
	[[gnu::always_inline]] Argon<uint32_t> fed_read(Argon<uint32_t> ramp) const {
		const Argon<float> five_back = fed_.eight_back.template Extract<3>(fed_.four_back); // y[i−5], …, y[i−2]
		const Argon<float> mean = (fed_.four_back + five_back) * Argon<float>{0.5f};
		const Argon<float> offset =
		    (fed_.amount * mean).Max(Argon<float>{-kFeedbackClip}).Min(Argon<float>{kFeedbackClip});
		return ramp + offset.ConvertTo<int32_t, 32>().As<uint32_t>();
	}
	/// With kFed: the feedback moved on past 4 samples that came out @p now
	[[gnu::always_inline]] void fed_on(Argon<float> now) {
		fed_.eight_back = fed_.four_back;
		fed_.four_back = now;
		fed_.amount = fed_.amount + splat_here(fed_.amount_step);
	}
	/// The ramp's step over 4 samples, as a vector: broadcast here if kTight
	[[gnu::always_inline]] Argon<uint32_t> step_here() const {
		if constexpr (kTight) {
			return splat_here(step_scalar_);
		}
		else {
			return step_;
		}
	}

public:
	/// After @p n samples read as @p source said: moves @p state's history on, its read phase to where sample n − 1
	/// was read, and its running phase to where @p source leaves it. Returns the block's last sample, for the caller
	/// to hold once it's done with it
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
		const uint32_t ramp_end = state.phase + (increment_ * static_cast<uint32_t>(n));
		uint32_t last_read = ramp_end; // on the ramp, unless the source read it elsewhere
		if constexpr (!Source::kPlain) {
			alignas(16) std::array<uint32_t, 4> lanes;
			last_read_.StoreTo(lanes.data());
			last_read = lanes[(n - 1) & 3];
		}
		state.read_phase = last_read;
		state.phase = source.phase_after(ramp_end, last_read);
		return last[real - 1];
	}

private:
	/// The 4 samples before the block: the history's last 3, then the held one (lane 3, the sample before the next
	/// vector's). The held one rather than the history's last, which is that sample before its band limiting
	static Argon<float> before_block(const UnitState& state) {
		alignas(16) std::array<float, 4> past{state.history[2], state.history[3], state.history[4], state.held};
		return Argon<float>::Load(past.data());
	}

	/// Its own ramp, as wide as @p Phases
	template <class Phases>
	[[nodiscard]] Phases ramp() const {
		if constexpr (std::is_same_v<Phases, Argon<uint32_t>>) {
			return ramp_;
		}
		else if constexpr (kTight) {
			return {ramp_, ramp_ + splat_here(step_scalar_)};
		}
		else {
			return {ramp_, ramp_ + step_};
		}
	}

	/// The ramp on by @p vectors vectors of 4
	[[gnu::always_inline]] void advance(uint32_t vectors) {
		if constexpr (kTight) {
			ramp_ = ramp_ + splat_here(step_scalar_ * vectors);
		}
		else {
			ramp_ = vectors == 1 ? ramp_ + step_ : ramp_ + step_ + step_;
		}
	}

	/// The core at @p read: 8 at once if it's written for 8 (kEightWide), else 4 at a time
	template <class V>
	[[gnu::always_inline]] V evaluate(UintOf<V> read, int32_t i) const {
		if constexpr (std::is_same_v<V, Vec4<float>> || kEightWide<C>) {
			return C::evaluate(coeffs_, ramps_.template lanes<V>(read, i));
		}
		else {
			return {C::evaluate(coeffs_, ramps_.lanes(read.a, i)), C::evaluate(coeffs_, ramps_.lanes(read.b, i + 4))};
		}
	}

	const typename C::Coeffs& coeffs_;
	ParamRamps ramps_;
	Argon<uint32_t> ramp_;
	Argon<uint32_t> step_;
	uint32_t step_scalar_; ///< step_, for kTight
	uint32_t increment_;
	Argon<float> before_;
	Argon<float> earlier_;      ///< The vector before before_, for the history
	Argon<uint32_t> last_read_; ///< Where the last vector was read (unused, so dropped, for a plain ramp)
	/// With kFed, the feedback's state
	struct Fed {
		Argon<float> amount;     ///< The feedback amount for the next 4 samples
		float amount_step;       ///< Its change over 4 samples
		Argon<float> four_back;  ///< The outputs 4 to 1 back
		Argon<float> eight_back; ///< Those before: lane 3 is the output 5 back
	};
	struct NotFed {};
	/// Empty unless kFed: a stream without feedback mustn't carry it, or it's too big for GCC to keep in registers
	/// (the trap the reference to Coeffs avoids), and its loop's state goes to the stack every pass
	[[no_unique_address]] std::conditional_t<kFed, Fed, NotFed> fed_;

	/// The feedback's state at the block's start (as ParamRamp's Cursor and render_fed_back_lagged() start it)
	static std::conditional_t<kFed, Fed, NotFed> fed_from(BlockParams::Ramp feedback, float per_n,
	                                                      const UnitState& state) {
		if constexpr (kFed) {
			const float per_sample = (feedback.end - feedback.start) * per_n;
			return {.amount = Argon<float>{feedback.start}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, per_sample),
			        .amount_step = per_sample * 4.f,
			        .four_back = Argon<float>::Load(state.history.data() + 1),
			        .eight_back = Argon<float>{state.history[0]}};
		}
		else {
			return {};
		}
	}
};

/// Where a unit's samples are read in stream_unit(), its phase source:
///  - read(i, phases): moves @p phases (4 or 8: Argon<uint32_t> or Vec8<uint32_t>) from the unit's own ramp for
///    samples i on to where they're read
///  - phase_after(ramp_end, last_read): the unit's running phase after the block (UnitState::phase), given where its
///    own ramp ends and where its last sample was read
///  - kPlain: it's the ramp itself (read() is never called), which render_unit_into() band limits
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
	template <class Phases>
	static void read(int32_t /*i*/, Phases& /*phases*/) {}
	static uint32_t phase_after(uint32_t ramp_end, uint32_t /*last_read*/) { return ramp_end; }
};
struct StoredOffsets {
	static constexpr bool kPlain = false;
	static constexpr bool kTight = false;
	static constexpr bool kBandLimits = false;
	const uint32_t* offsets;
	template <class Phases>
	[[gnu::always_inline]] void read(int32_t i, Phases& phases) const {
		phases = phases + Phases::Load(offsets + i);
	}
	static uint32_t phase_after(uint32_t ramp_end, uint32_t /*last_read*/) { return ramp_end; }
};

template <OscillatorCore C, bool kTight, bool kFed>
template <class V>
inline V UnitStream<C, kTight, kFed>::next(int32_t i) {
	PlainRamp plain;
	return next<V>(i, plain);
}

/// Offsets made as their target renders: unit @p Core (a warper's base shape) a vector at a time, through @p Modulate
/// (its warp's, turning samples into offsets). Neither's ever stored. finish() moves the unit on once its target's
/// done.
///
/// Band limits its target too, if it's given somewhere to record where the target read each sample: the offsets are
/// smooth (a sine's), changing at most `slew` a sample, so band_limit_smooth() finds the crossings from the record.
/// @tparam kFed Whether the unit's own output feeds back into its phase (UnitStream's kFed)
template <OscillatorCore Core, class Modulate, bool kFed = false>
struct StreamedOffsets {
	static constexpr bool kPlain = false;
	static constexpr bool kTight = true;      ///< Two units in one loop
	static constexpr bool kBandLimits = true; ///< When `record` is set (else there's nothing to band limit)
	UnitStream<Core, true, kFed> unit;
	Modulate modulate;
	uint32_t* record; ///< Null, or where to write each sample's read phase (room for n rounded up to 4)
	uint32_t slew;    ///< The most the offsets change from one sample to the next, UQ32

	template <class Phases>
	[[gnu::always_inline]] void read(int32_t i, Phases& phases) {
		phases = phases + modulate(unit.template next<VecLike<Phases, float>>(i));
		if (record != nullptr) {
			phases.StoreTo(record + i);
		}
	}
	static uint32_t phase_after(uint32_t ramp_end, uint32_t /*last_read*/) { return ramp_end; }

	/// The target's corrections, from the record (band_limit_smooth()). (Testing every step 4 at a time instead, as
	/// the stored path does, was dearer on the A9 even where the bound's loose: it works a correction out in every
	/// lane)
	template <OscillatorCore C, class Sink>
	void band_limit(Sink&& add, int32_t n, uint32_t previous, uint32_t /*phase*/, uint32_t increment,
	                const typename C::Coeffs& coeffs, const ParamRamps& ramps) const {
		if (record != nullptr) {
			driver_internal::band_limit_smooth<C>(add, n, previous, record, increment, slew, coeffs, ramps);
		}
	}
	/// Moves the unit (the warper) on, as its target's done
	void finish(int32_t n, UnitState& state) { state.held = unit.finish(n, PlainRamp{}, state); }
};

/// The one pass under render_unit_into() and the FM warper's streaming: renders @p C over a block one sample late
/// (UnitStream), read where @p source says, handing the output samples to @p consume(i, samples) as they're made:
/// the block's samples i on, 8 at a time (Vec8<float>) while there's room, then 4 (Argon<float>). The last pass is
/// whole, past n: room for n rounded up to 4. Returns the block's last sample, for the caller to hold.
/// @param coeffs C::coeffs(params), worked out by the caller
template <OscillatorCore C, class Source, class Consume>
[[gnu::always_inline]] inline float stream_unit(const typename C::Coeffs& coeffs, int32_t n, uint32_t increment,
                                                const BlockParams& params, float per_n, Source& source,
                                                UnitState& state, Consume&& consume) {
	UnitStream<C, Source::kTight> unit{coeffs, increment, params, per_n, state};
	int32_t i = 0;
	for (; i + 4 < n; i += 8) {
		consume(i, unit.template next<Vec8<float>>(i, source));
	}
	if (i < n) {
		consume(i, unit.template next<Vec4<float>>(i, source));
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
/// Inlined into its caller, always: the phase source is passed by reference, and out of line its state (a fused
/// warper's whole unit) would live in memory, loaded and stored every pass
/// @param coeffs C::coeffs(params), from a caller that has them already (the overload below works them out)
template <OscillatorCore C, bool kAdd, class Source>
[[gnu::always_inline]] inline void render_unit_into(const typename C::Coeffs& coeffs, int32_t* out, int32_t n,
                                                    uint32_t increment, const BlockParams& params, float per_n,
                                                    OutputGain gain, bool band_limit, Source&& source,
                                                    UnitState& state) {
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
	auto scale_step_here = [&]() __attribute__((always_inline)) {
		if constexpr (S::kTight) {
			return splat_here(step);
		}
		else {
			return scale_step;
		}
	};
	auto to_out = [&]<class V>(int32_t i, V samples) __attribute__((always_inline)) {
		using Q = VecLike<V, int32_t>;
		V level = widen<V>(scale);
		if constexpr (!std::is_same_v<V, Argon<float>>) {
			level.b = scale + scale_step_here();
		}
		Q q = (samples * level).template ConvertTo<int32_t>();
		if constexpr (kAdd) {
			q = q + Q::Load(out + i);
		}
		q.StoreTo(out + i);
		if constexpr (std::is_same_v<V, Argon<float>>) {
			scale = scale + scale_step_here();
		}
		else {
			scale = level.b + scale_step_here();
		}
	};
	float held = stream_unit<C>(coeffs, n, increment, params, per_n, source, state, to_out);

	// (A smooth core has no edges of its own, but a source's restarts still make jumps in it)
	if constexpr ((S::kPlain && !kSmoothCore<C>) || S::kBandLimits) {
		if (band_limit) {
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

/// render_unit_into(), working out the core's Coeffs itself
template <OscillatorCore C, bool kAdd, class Source>
[[gnu::always_inline]] inline void render_unit_into(int32_t* out, int32_t n, uint32_t increment,
                                                    const BlockParams& params, float per_n, OutputGain gain,
                                                    bool band_limit, Source&& source, UnitState& state) {
	render_unit_into<C, kAdd>(C::coeffs(params), out, n, increment, params, per_n, gain, band_limit,
	                          std::forward<Source>(source), state);
}

} // namespace deluge::dsp::fixed::analog
