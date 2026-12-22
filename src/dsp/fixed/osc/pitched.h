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
#include <algorithm>
#include <argon.hpp> // NEON, or SIMDe's stand-in for it on a host
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief The core of the pitched exciters (PITCHED_NOISE and PULSED): a fixed random waveform table, how many steps a
/// period is cut into, the loop that repeats a waveform crossfaded between two step counts, and the one that places a
/// pulse train with randomly flipped signs.
///
/// Nothing here depends on the physical engine, so the table is the same in every build and every voice.
namespace deluge::dsp::fixed::pitched {

inline constexpr uint32_t kStepsLog2 = 8;    ///< A period is cut into at most 2^8 steps
inline constexpr uint32_t kMinStepsLog2 = 2; ///< and at least 2^2

/// A well-mixed 32-bit hash (Chris Wellons' lowbias32)
constexpr uint32_t lowbias32(uint32_t x) {
	x ^= x >> 16;
	x *= 0x7feb352du;
	x ^= x >> 15;
	x *= 0x846ca68bu;
	x ^= x >> 16;
	return x;
}

namespace detail {

constexpr size_t kTableSize = size_t{1} << kStepsLog2;

/// Waveform @p w: hashed values, made zero-mean at every stride and scaled to a peak of 1.
///
/// The 4 entries at stride 64 have their mean taken off. Then at each finer stride only the entries it adds (the odd
/// multiples of the stride) have their own mean taken off, so the coarser strides stay zero-mean. Cutting the period
/// into fewer steps therefore drops detail without leaving an offset.
constexpr std::array<float, kTableSize> make_waveform(uint32_t w) {
	std::array<double, kTableSize> v{};
	for (size_t i = 0; i < kTableSize; i++) {
		v[i] = static_cast<double>(static_cast<int32_t>(lowbias32(static_cast<uint32_t>(i) + 256u * w + 1u)))
		       / 2147483648.;
	}
	constexpr size_t coarsest = kTableSize / 4;
	double sum = 0.;
	for (size_t i = 0; i < kTableSize; i += coarsest) {
		sum += v[i];
	}
	for (size_t i = 0; i < kTableSize; i += coarsest) {
		v[i] -= sum / 4.;
	}
	for (size_t stride = coarsest / 2; stride >= 1; stride /= 2) {
		size_t count = 0;
		sum = 0.;
		for (size_t i = stride; i < kTableSize; i += 2 * stride) {
			sum += v[i];
			count++;
		}
		for (size_t i = stride; i < kTableSize; i += 2 * stride) {
			v[i] -= sum / static_cast<double>(count);
		}
	}
	double peak = 0.;
	for (const double x : v) {
		peak = std::max(peak, x < 0. ? -x : x);
	}
	std::array<float, kTableSize> out{};
	for (size_t i = 0; i < kTableSize; i++) {
		out[i] = static_cast<float>(v[i] / peak);
	}
	return out;
}

} // namespace detail

/// The two sources' waveforms: source 0 reads the first, source 1 the second
inline constexpr std::array<std::array<float, detail::kTableSize>, 2> kWaveforms = {detail::make_waveform(0),
                                                                                    detail::make_waveform(1)};

/// A pitched exciter's running state
struct PitchedState {
	/// Cycles, UQ32. render_periodic() leaves the phase of the sample after the block (sample n) here, and
	/// render_pulses() the phase of the block's last sample (sample n − 1). Either way 0 is a note's start: a waveform
	/// from its top, or a pulse train's first pulse at its first sample
	uint32_t phase;
	float carry;     ///< The part of a pulse that spills past the block's end
	uint32_t random; ///< The sign flips' generator state (odd)

	/// Starts a note; the carry and the generator carry on
	void reset() { phase = 0; }
};

/// The most steps (as a power of 2) a period at @p increment may be cut into: no more than it has samples, so a step
/// is never shorter than a sample, and from kMinStepsLog2 up to kStepsLog2
constexpr uint32_t max_steps_log2(uint32_t increment) {
	const auto fits = static_cast<uint32_t>(std::countl_zero(increment));
	return std::clamp(fits, kMinStepsLog2, kStepsLog2);
}

/// How many steps a period is cut into: 2^log2, a crossfade from 2^coarse steps to 2^fine
struct Steps {
	float log2;      ///< b, from kMinStepsLog2 up to the note's max_steps_log2()
	uint32_t coarse; ///< b rounded down
	uint32_t fine;   ///< coarse + 1, held to the note's max_steps_log2()
	float blend;     ///< How much of the fine: b's fraction, from 0 up to (not including) 1
};

/// The steps for @p u, from 0 to 1, at @p increment. 0 is 4 steps (b = 2) and 1 the most the note can use (b = its
/// max_steps_log2()), with b = 2 + u·(max − 2) in between, so every note has the whole range. A NaN counts as 0
inline Steps steps_for(float u, uint32_t increment) {
	const uint32_t most = max_steps_log2(increment);
	const float held = u > 0.f ? std::min(u, 1.f) : 0.f;
	// At u = 1 it's the max exactly, rounded down to it
	const float b = static_cast<float>(kMinStepsLog2) + (held * static_cast<float>(most - kMinStepsLog2));
	const auto coarse = static_cast<uint32_t>(b);
	return {.log2 = b, .coarse = coarse, .fine = std::min(coarse + 1u, most), .blend = b - static_cast<float>(coarse)};
}

/// The next random number from -2^23 up to (not including) 2^23: the generator's top 24 bits
inline int32_t next_signed24(PitchedState& s) {
	s.random *= 69069u;
	return static_cast<int32_t>(s.random) >> 8;
}

namespace detail {

/// One step count's read of a waveform: the entries between its steps, as a mask on an index and as the index's step
struct StepRead {
	uint32_t mask;   ///< The top bits of an 8-bit index a step keeps
	uint32_t stride; ///< The table entries from one step to the next
	int32_t shift;   ///< Brings the phase's bits below the step to the top

	explicit StepRead(uint32_t steps_log2)
	    : mask{(0xFFu << (kStepsLog2 - steps_log2)) & 0xFFu}, stride{1u << (kStepsLog2 - steps_log2)},
	      shift{static_cast<int32_t>(steps_log2)} {}
};

/// Lane @p L of @p from and @p to: the table's entries at the start and end of the step @p phase is in, cut as
/// @p read. The index is worked out on the ARM side and the values loaded straight into the lanes
template <size_t L>
[[gnu::always_inline]] inline void load_step(Argon<float>& from, Argon<float>& to, const float* table, uint32_t phase,
                                             const StepRead& read) {
	const uint32_t index = (phase >> 24) & read.mask;
	from = from.LoadToLane<L>(table + index);
	to = to.LoadToLane<L>(table + ((index + read.stride) & (kTableSize - 1)));
}

} // namespace detail

/// Render @p n samples of @p waveform, repeated at @p increment and cut into @p steps, into @p out, four at a time. It
/// writes on through n rounded up to 8, so a filter after it may read whole eights.
///
/// For each step count, a step's start is the phase's top bits, each a table entry 2^(8 − steps) on from the last.
/// Between one step's entry and the next it's interpolated by the phase's bits below the step. Fewer steps read every
/// other entry, then every fourth and so on, so a coarser waveform is the finer one with every other step dropped, and
/// a high note's is the same one with steps dropped.
///
/// Both the coarse and the fine step counts are read every sample, and crossfaded by @p steps' blend, so it morphs
/// between neighbouring step counts and costs the same at every setting.
///
/// The samples past n carry the waveform on, for the filter only: the next block starts at sample n's phase.
inline void render_periodic(int32_t n, uint32_t increment, const Steps& steps,
                            const std::array<float, detail::kTableSize>& waveform, PitchedState& state, float* out) {
	const detail::StepRead coarse{steps.coarse};
	const detail::StepRead fine{steps.fine};
	const Argon<float> blend{steps.blend};
	const float* table = waveform.data();
	uint32_t phase = state.phase;
	const int32_t end = (n + 7) & ~7;
	for (int32_t i = 0; i < end; i += 4) {
		const uint32_t p0 = phase;
		const uint32_t p1 = p0 + increment;
		const uint32_t p2 = p1 + increment;
		const uint32_t p3 = p2 + increment;
		phase = p3 + increment;
		Argon<float> coarse_from{0.f};
		Argon<float> coarse_to{0.f};
		Argon<float> fine_from{0.f};
		Argon<float> fine_to{0.f};
		detail::load_step<0>(coarse_from, coarse_to, table, p0, coarse);
		detail::load_step<0>(fine_from, fine_to, table, p0, fine);
		detail::load_step<1>(coarse_from, coarse_to, table, p1, coarse);
		detail::load_step<1>(fine_from, fine_to, table, p1, fine);
		detail::load_step<2>(coarse_from, coarse_to, table, p2, coarse);
		detail::load_step<2>(fine_from, fine_to, table, p2, fine);
		detail::load_step<3>(coarse_from, coarse_to, table, p3, coarse);
		detail::load_step<3>(fine_from, fine_to, table, p3, fine);
		const Argon<uint32_t> phases{p0, p1, p2, p3};
		const Argon<float> coarse_fraction = phases.ShiftLeft(coarse.shift).ConvertTo<float, 32>();
		const Argon<float> fine_fraction = phases.ShiftLeft(fine.shift).ConvertTo<float, 32>();
		const Argon<float> coarse_value = coarse_from.MultiplyAdd(coarse_to - coarse_from, coarse_fraction);
		const Argon<float> fine_value = fine_from.MultiplyAdd(fine_to - fine_from, fine_fraction);
		coarse_value.MultiplyAdd(fine_value - coarse_value, blend).StoreTo(out + i);
	}
	state.phase += static_cast<uint32_t>(n) * increment;
}

namespace detail {

/// @p value into @p out from sample @p from up to @p to: one at a time up to a whole four, then four at a time
[[gnu::always_inline]] inline void fill(float* out, int32_t from, int32_t to, float value) {
	int32_t i = from;
	for (; i < to && (i & 3) != 0; i++) {
		out[i] = value;
	}
	const Argon<float> four{value};
	for (; i + 4 <= to; i += 4) {
		four.StoreTo(out + i);
	}
	for (; i < to; i++) {
		out[i] = value;
	}
}

} // namespace detail

/// Render @p n samples of a pulse train at @p increment into @p out. It writes on through n rounded up to 8, so a
/// filter after it may read whole eights.
///
/// Each sample first moves the phase on by the increment, so state.phase is the phase at the block's last sample. Each
/// time the phase passes a whole cycle there's a pulse of 1, its sign flipped when next_signed24() is below
/// (2·@p flip − 1)·2^23: a chance of @p flip. A phase that's exactly on a whole cycle hasn't passed it yet: the next
/// sample does. So a note, which starts from phase 0, opens with a whole pulse, all of it in its first sample.
///
/// A pulse that falls δ of a sample (more than 0, up to 1) before the first sample past it is split between that sample
/// (δ of it) and the next (1 − δ): placed by linear interpolation, one sample late, so none of it falls before the
/// block. What falls past the block's end waits in state.carry, for the next block's first sample.
///
/// The increment is held to 1 .. 2^31 − 1, so a sample passes at most one pulse. Every sample has the train's mean
/// taken off: what its pulses add up to over a cycle on average, 1 − 2·flip, times the increment over 2^32.
///
/// The samples between pulses are filled with that, four at a time where they can be. Each pulse is found by dividing
/// how far the phase has to go by the increment, and added with scalar adds. The sign is drawn at every pulse, so it
/// costs the same at every flip.
inline void render_pulses(int32_t n, uint32_t increment, float flip, PitchedState& state, float* out) {
	const uint32_t inc = std::clamp<uint32_t>(increment, 1u, 0x7FFFFFFFu);
	// 1 / increment, by NEON's estimate, so it doesn't hold the A9 up as a VFP divide would
	const float over_inc = neon::reciprocal<2>(Argon<float>{static_cast<float>(inc)}).GetLane<0>();
	// The sign flips when next_signed24() is below (2·flip − 1)·2^23, rounded up, decided on the ARM side
	const auto flip_below = static_cast<int32_t>(std::ceil(((2.f * flip) - 1.f) * 0x1p23f));
	// What the pulses add up to over a cycle, on average, spread over its samples
	const float dc = (1.f - (2.f * flip)) * static_cast<float>(inc) * 0x1p-32f;
	uint32_t phase = state.phase;
	int32_t last = -1;         // the last sample whose phase is worked out
	int32_t filled = 0;        // the samples before this one are written, but for later
	float later = state.carry; // the last pulse's second part, which goes into sample filled
	while (true) {
		// The phase passes the next whole cycle (it may be on it) in the first step that goes beyond it: after the
		// whole steps up to it and one more
		const uint32_t distance = 0u - phase;
		const uint32_t whole_steps = distance / inc;
		if (whole_steps >= static_cast<uint32_t>(n - 1 - last)) {
			break;
		}
		const int32_t at = last + static_cast<int32_t>(whole_steps) + 1;
		phase += (whole_steps + 1u) * inc;
		detail::fill(out, filled, at + 1, -dc);
		out[filled] += later;
		// How far before sample at the phase passed the cycle, in samples: more than 0, up to 1. (The phase is now
		// more than 0 and at most the increment)
		const float delta = static_cast<float>(phase) * over_inc;
		const uint32_t flipped = next_signed24(state) < flip_below ? 0x80000000u : 0u;
		const float height = std::bit_cast<float>(std::bit_cast<uint32_t>(1.f) | flipped);
		out[at] += delta * height;
		later = (1.f - delta) * height;
		filled = at + 1;
		last = at;
	}
	phase += static_cast<uint32_t>(n - 1 - last) * inc;
	detail::fill(out, filled, (n + 7) & ~7, -dc);
	state.carry = 0.f;
	*(filled < n ? out + filled : &state.carry) += later;
	state.phase = phase;
}

} // namespace deluge::dsp::fixed::pitched
