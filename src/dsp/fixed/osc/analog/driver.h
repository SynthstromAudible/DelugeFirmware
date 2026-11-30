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
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cstdint>
#include <span>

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

/// What a unit (an oscillator, or a warper's base shape) keeps between blocks
struct UnitState {
	uint32_t phase = 0;             ///< The running phase before the next sample, without warps or feedback
	uint32_t read_phase = 0;        ///< The phase its last sample was read at, warps and feedback included
	float held = 0.f;               ///< Its last sample, not output yet
	std::array<float, 5> history{}; ///< Its last five samples' values, oldest first, for feedback
};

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

/// One param ramped across a block: 4 samples at a time, or one sample's value
class ParamRamp {
public:
	ParamRamp(BlockParams::Ramp ramp, int32_t n)
	    : start_{ramp.start}, per_sample_{(ramp.end - ramp.start) / static_cast<float>(n)},
	      value_{Argon<float>{ramp.start}.MultiplyAdd(Argon<float>{1.f, 2.f, 3.f, 4.f}, per_sample_)},
	      step_{per_sample_ * 4.f} {}

	/// The next 4 samples' values
	[[nodiscard]] Argon<float> lanes() const { return value_; }
	void advance() { value_ = value_ + step_; }
	/// Sample @p k's value
	[[nodiscard]] float at(int32_t k) const { return start_ + (per_sample_ * static_cast<float>(k + 1)); }

private:
	float start_;
	float per_sample_;
	Argon<float> value_;
	Argon<float> step_;
};

/// The three params' ramps
class ParamRamps {
public:
	ParamRamps(const BlockParams& params, int32_t n)
	    : timbre_{params.timbre, n}, colour_{params.colour, n}, shape_{params.shape, n} {}

	/// Lanes for the next 4 samples at @p phase
	[[nodiscard]] Lanes lanes(Argon<uint32_t> phase) const {
		return {.phase = phase, .timbre = timbre_.lanes(), .colour = colour_.lanes(), .shape = shape_.lanes()};
	}
	/// Lanes at sample @p k's params, all four lanes at @p phase
	[[nodiscard]] Lanes lanes_at(Argon<uint32_t> phase, int32_t k) const {
		return {.phase = phase,
		        .timbre = Argon<float>{timbre_.at(k)},
		        .colour = Argon<float>{colour_.at(k)},
		        .shape = Argon<float>{shape_.at(k)}};
	}
	void advance() {
		timbre_.advance();
		colour_.advance();
		shape_.advance();
	}

private:
	ParamRamp timbre_;
	ParamRamp colour_;
	ParamRamp shape_;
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

/// Correct the edge @p edge crossed as @p c says, between the sample at @p before and the one after it, at sample
/// @p k's params
template <OscillatorCore C>
[[gnu::always_inline]] inline void correct(float* before, const Crossing& c, const Edge& edge,
                                           const typename C::Coeffs& coeffs, const ParamRamps& params, int32_t k) {
	const EdgeSize size = edge_size<C>(coeffs, params.lanes_at(Argon<uint32_t>{0u}, k), edge.phase);
	if (edge.kind == Edge::Kind::JUMP) {
		add_blep(before, c.t, c.forward ? size.jump : -size.jump);
	}
	else {
		// The slope's change per sample is the same either way round: the step's size scales it
		add_blamp(before, c.t, size.slope_change * static_cast<float>(c.distance) * 0x1p-32f);
	}
}

/// Call @p f(k, past) for each sample k of an @p n sample block whose phase is the first past a crossing of @p edge,
/// in order. @p past is how far past the edge sample k is, in phase units, exactly.
/// @param phase The phase before the block (sample k plays at phase + (k + 1) · increment)
/// @param reciprocal 1 / increment
template <typename F>
[[gnu::always_inline]] inline void for_each_crossing(int32_t n, uint32_t phase, uint32_t edge, uint32_t increment,
                                                     float reciprocal, F&& f) {
	uint32_t x = phase - edge; // the phase measured from the edge
	int32_t k = -1;
	while (true) {
		// The next crossing is floor(y / increment) + 1 samples on. The float estimate is within 1 of that while it is
		// small enough to matter, and the remainder fixes it up exactly
		const uint32_t y = ~x;
		const float estimate = static_cast<float>(y) * reciprocal;
		if (estimate >= static_cast<float>(n - k + 1)) {
			return;
		}
		auto quotient = static_cast<uint32_t>(estimate);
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

/// Pass 2 on a ramp: the naive wave, phases made in registers. @p out is sample 0
template <OscillatorCore C>
void render_ramp(float* out, int32_t n, uint32_t phase, uint32_t increment, const typename C::Coeffs& coeffs,
                 ParamRamps params) {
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
                     const typename C::Coeffs& coeffs, const ParamRamps& params, const EdgeList& edges) {
	if (increment == 0) {
		return;
	}
	const float reciprocal = 1.f / static_cast<float>(increment);
	const float increment_cycles = static_cast<float>(increment) * 0x1p-32f;
	for (const Edge& edge : edges) {
		const Crossing first = crossing(previous, phase + increment, edge.phase);
		if (first.crossed) {
			correct<C>(out - 1, first, edge, coeffs, params, 0);
		}
		for_each_crossing(n, phase, edge.phase, increment, reciprocal, [&](int32_t k, uint32_t past) {
			if (k == 0) {
				return; // done above
			}
			const float t = std::min(static_cast<float>(past) * reciprocal, 1.f);
			const EdgeSize size = edge_size<C>(coeffs, params.lanes_at(Argon<uint32_t>{0u}, k), edge.phase);
			if (edge.kind == Edge::Kind::JUMP) {
				add_blep(out + k - 1, t, size.jump);
			}
			else {
				add_blamp(out + k - 1, t, size.slope_change * increment_cycles);
			}
		});
	}
}

/// Passes 1 and 2 with a phase effect: φ′ into @p phases, then the naive wave read at it. @p out is sample 0
template <OscillatorCore C>
void render_warped(float* out, uint32_t* phases, int32_t n, uint32_t phase, uint32_t increment,
                   const uint32_t* phase_offset, const typename C::Coeffs& coeffs, ParamRamps params) {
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

/// A ramp across a block with every lane at the same sample's value, for the serial feedback loop
class SplatRamp {
public:
	SplatRamp(BlockParams::Ramp ramp, int32_t n)
	    : step_{(ramp.end - ramp.start) / static_cast<float>(n)}, value_{Argon<float>{ramp.start} + step_} {}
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
                     const uint32_t* phase_offset, BlockParams::Ramp feedback, const typename C::Coeffs& coeffs,
                     const BlockParams& params, const std::array<float, 5>& history) {
	SplatRamp amount{feedback, n};
	SplatRamp timbre{params.timbre, n};
	SplatRamp colour{params.colour, n};
	SplatRamp shape{params.shape, n};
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
                            const uint32_t* phase_offset, BlockParams::Ramp feedback, const typename C::Coeffs& coeffs,
                            ParamRamps params, const std::array<float, 5>& history) {
	ParamRamp amount{feedback, n};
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
/// without branches. @p out is sample 0, and out[−1] the held sample
template <OscillatorCore C, Edge::Kind kKind>
void band_limit_stored_edge(float* out, const uint32_t* phases, int32_t n, uint32_t previous,
                            const typename C::Coeffs& coeffs, ParamRamps params, uint32_t edge) {
	const Argon<uint32_t> at_edge{edge};
	const Argon<uint32_t> before_edge{edge - 1u};
	const Argon<uint32_t> left_of_edge{edge - kSlopeSpan};
	const Argon<uint32_t> right_of_edge{edge + kSlopeSpan};
	const Argon<float> zero{0.f};
	Argon<uint32_t> last{previous};
	for (int32_t i = 0; i < n; i += 4) {
		const auto now = Argon<uint32_t>::Load(phases + i);
		const Argon<uint32_t> prev = last.Extract<3>(now); // {φ′[i−1], φ′[i], φ′[i+1], φ′[i+2]}
		const Argon<int32_t> step = (now - prev).As<int32_t>();
		const auto forward = step > Argon<int32_t>{0};
		const Argon<uint32_t> distance = step.Absolute().As<uint32_t>();

		// As crossing(), for 4 steps at once
		const Argon<uint32_t> gate = forward.Select(now - at_edge, prev - at_edge);
		const Argon<uint32_t> past = forward.Select(now - at_edge, at_edge - now);
		using Mask = decltype(gate < distance);
		const auto crossed = (gate < distance) & Mask{Argon<int32_t>::Iota(i) < Argon<int32_t>{n}};
		const Argon<float> t =
		    (past.ConvertTo<float>() * distance.ConvertTo<float>().ReciprocalEstimateRefine(1)).Min(Argon<float>{1.f});
		const Argon<float> u = Argon<float>{1.f} - t;

		const Lanes lanes = params.lanes(at_edge);
		const Argon<float> after = C::evaluate(coeffs, lanes);
		Lanes at_before = lanes;
		at_before.phase = before_edge;
		const Argon<float> before = C::evaluate(coeffs, at_before);

		Argon<float> here;
		Argon<float> earlier;
		if constexpr (kKind == Edge::Kind::JUMP) {
			// Going backwards the sample before the crossing has the value after the edge
			const Argon<float> jump = forward.Select(after - before, before - after);
			here = (jump * u * u) * Argon<float>{-0.5f};
			earlier = (jump * t * t) * Argon<float>{0.5f};
		}
		else {
			Lanes at_left = lanes;
			at_left.phase = left_of_edge;
			Lanes at_right = lanes;
			at_right.phase = right_of_edge;
			const Argon<float> left = C::evaluate(coeffs, at_left);
			const Argon<float> right = C::evaluate(coeffs, at_right);
			// The slope's change per sample is the same either way round: the step's size scales it
			const Argon<float> change = ((right - after) - (before - left)) * Argon<float>{kPerCycle}
			                            * (distance.ConvertTo<float>() * Argon<float>{0x1p-32f});
			constexpr float kSixth = 1.f / 6.f;
			here = (change * u * u * u) * Argon<float>{kSixth};
			earlier = (change * t * t * t) * Argon<float>{kSixth};
		}
		here = crossed.Select(here, zero);
		earlier = crossed.Select(earlier, zero);

		// earlier's lanes 1–3 land on this vector's samples 0–2, lane 0 on the sample before (at i = 0, the held one)
		(Argon<float>::Load(out + i) + here + earlier.Extract<1>(zero)).StoreTo(out + i);
		out[i - 1] += earlier.GetLane<0>();

		last = now;
		params.advance();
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
/// @return The block's n output samples, float ±1: the start of @p work
template <OscillatorCore C>
std::span<const float> render_unit(std::span<float> work, int32_t n, uint32_t increment, const BlockParams& params,
                                   BlockParams::Ramp feedback, FeedbackPath feedback_path, const Effects& effects,
                                   bool band_limit, UnitState& state, std::span<uint32_t> phase_scratch) {
	using namespace driver_internal;
	if (n == 0) {
		return {};
	}
	const typename C::Coeffs coeffs = C::coeffs(params);
	const ParamRamps ramps{params, n};
	work[0] = state.held;
	float* samples = work.data() + 1; // sample 0; samples[−1] is the held one
	const bool fed_back = feedback.start != 0.f || feedback.end != 0.f;

	if (!fed_back && effects.phase_offset.empty()) {
		render_ramp<C>(samples, n, state.phase, increment, coeffs, ramps);
		if (band_limit) {
			band_limit_ramp<C>(samples, n, state.read_phase, state.phase, increment, coeffs, ramps, C::edges(coeffs));
		}
		state.read_phase = state.phase + (increment * static_cast<uint32_t>(n));
	}
	else {
		uint32_t* phases = phase_scratch.data();
		const uint32_t* offsets = effects.phase_offset.empty() ? nullptr : effects.phase_offset.data();
		if (fed_back) {
			render_with_feedback<C>(feedback_path, samples, phases, n, increment, offsets, feedback, coeffs, params,
			                        ramps, state);
		}
		else {
			render_warped<C>(samples, phases, n, state.phase, increment, offsets, coeffs, ramps);
		}
		if (band_limit) {
			for (const Edge& edge : C::edges(coeffs)) {
				if (edge.kind == Edge::Kind::JUMP) {
					band_limit_stored_edge<C, Edge::Kind::JUMP>(samples, phases, n, state.read_phase, coeffs, ramps,
					                                            edge.phase);
				}
				else {
					band_limit_stored_edge<C, Edge::Kind::CORNER>(samples, phases, n, state.read_phase, coeffs, ramps,
					                                              edge.phase);
				}
			}
		}
		state.read_phase = phases[n - 1];
	}
	if (!fed_back) {
		// So feedback turned on mid-note starts from what was heard
		remember(state.history, samples, n);
	}
	state.phase += increment * static_cast<uint32_t>(n);
	state.held = samples[n - 1];
	return work.first(static_cast<size_t>(n));
}

} // namespace deluge::dsp::fixed::analog
