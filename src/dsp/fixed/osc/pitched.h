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

/// Waveform @p w: hashed values, made zero-mean in every 4 entries 64 apart and scaled to a peak of 1.
///
/// A note reads its steps from an offset (PitchedState::offset): 4 steps are the entries offset, offset + 64,
/// offset + 128 and offset + 192, and more steps every 32nd, 16th and so on from there. Each such set is made up of the
/// sets of 4 at 64 apart, so with each of those zero-mean every set of steps a note can read is, from any offset, and
/// cutting the period into fewer steps drops detail without leaving an offset.
constexpr std::array<float, kTableSize> make_waveform(uint32_t w) {
	std::array<double, kTableSize> v{};
	for (size_t i = 0; i < kTableSize; i++) {
		v[i] = static_cast<double>(static_cast<int32_t>(lowbias32(static_cast<uint32_t>(i) + 256u * w + 1u)))
		       / 2147483648.;
	}
	constexpr size_t coarsest = kTableSize / 4;
	for (size_t offset = 0; offset < coarsest; offset++) {
		double sum = 0.;
		for (size_t i = offset; i < kTableSize; i += coarsest) {
			sum += v[i];
		}
		for (size_t i = offset; i < kTableSize; i += coarsest) {
			v[i] -= sum / 4.;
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
	uint32_t random; ///< The sign flips' and the note's waveform's generator state (odd)
	/// Where this note reads the table from, 0 to 63: which entries its steps are. Most heard at few steps, where it
	/// picks wholly other values
	uint8_t offset;
	/// What this note's step numbers are multiplied by, odd: the order it reads them in, and so which harmonics come
	/// out loud. Most heard at many steps; at 4 there are only two orders, a waveform and its reverse
	uint8_t multiplier;

	/// Starts a note: from the start of a waveform drawn for it, an offset and a multiplier. The carry and the
	/// generator carry on
	void reset() {
		phase = 0;
		random *= 69069u;
		offset = static_cast<uint8_t>(random >> 26);
		random *= 69069u;
		multiplier = static_cast<uint8_t>((random >> 24) | 1u);
	}
};

/// How many steps a period is cut into: 2^log2, a crossfade from 2^coarse steps to 2^fine
struct Steps {
	float log2;      ///< b, from kMinStepsLog2 up to the note's most_steps_log2()
	uint32_t coarse; ///< b rounded down
	uint32_t fine;   ///< coarse + 1, held to kStepsLog2
	float blend;     ///< How much of the fine: b's fraction, from 0 up to (not including) 1
};

/// The most steps a period at @p increment may be cut into, as log2: of the period's samples, 32 − log2(increment),
/// so a step is about a sample at the shortest, held to kMinStepsLog2 up to kStepsLog2. Not rounded to a whole power
/// of 2: log2(increment) is read off its float's exponent and mantissa, a straight line within each octave, so it
/// falls smoothly as the pitch rises and a glide moves the steps smoothly too
inline float most_steps_log2(uint32_t increment) {
	const auto bits = std::bit_cast<uint32_t>(static_cast<float>(increment));
	const float log2_increment = (static_cast<float>(bits) * 0x1p-23f) - 127.f;
	return std::clamp(32.f - log2_increment, static_cast<float>(kMinStepsLog2), static_cast<float>(kStepsLog2));
}

/// The steps for @p u, from 0 to 1, at @p increment. 0 is 4 steps (b = 2) and 1 the most the note can use (b = its
/// most_steps_log2()), with b = 2 + u·(most − 2) in between, so every note has the whole range. A NaN counts as 0.
/// Below the most, the finer of the two step counts crossfaded may step a little faster than a sample, by less than
/// twice, and only as much as b's fraction blends it in
inline Steps steps_for(float u, uint32_t increment) {
	const float most = most_steps_log2(increment);
	const float held = u > 0.f ? std::min(u, 1.f) : 0.f;
	const float b = static_cast<float>(kMinStepsLog2) + (held * (most - static_cast<float>(kMinStepsLog2)));
	const auto coarse = static_cast<uint32_t>(b);
	return {.log2 = b,
	        .coarse = coarse,
	        .fine = std::min(coarse + 1u, kStepsLog2),
	        .blend = b - static_cast<float>(coarse)};
}

/// The next random number from -2^23 up to (not including) 2^23: the generator's top 24 bits
inline int32_t next_signed24(PitchedState& s) {
	s.random *= 69069u;
	return static_cast<int32_t>(s.random) >> 8;
}

namespace detail {

/// How a note reads a waveform cut into coarse steps: step j is entry (multiplier·j·stride + offset) mod 256, the next
/// one multiplier·stride on, and the fine step between them half that.
///
/// Entry numbers are worked out in the top byte of 32 bits, as the phase has them, so mod 256 costs nothing: what goes
/// past 255 falls off the top
struct StepRead {
	uint32_t mask;       ///< The phase's bits that number its coarse step, its top ones
	uint32_t multiplier; ///< The note's, odd
	uint32_t offset;     ///< The note's, 0 to 63, in the top byte
	uint32_t between;    ///< The entries from a coarse step to the fine one after it, mod 256, in the top byte
	uint32_t next;       ///< The entries from a coarse step to the next, mod 256, in the top byte

	StepRead(const Steps& steps, const PitchedState& state)
	    : mask{0xFFFFFFFFu << (32 - steps.coarse)}, multiplier{state.multiplier},
	      offset{static_cast<uint32_t>(state.offset) << 24},
	      between{static_cast<uint32_t>(state.multiplier) << (32 - steps.fine)},
	      next{static_cast<uint32_t>(state.multiplier) << (32 - steps.coarse)} {}
};

/// Where entry @p top >> 24 of @p table is. The bits below the top byte must be 0: then one shift gives its offset in
/// bytes
[[gnu::always_inline]] inline const float* entry(const float* table, uint32_t top) {
	return reinterpret_cast<const float*>(reinterpret_cast<const char*>(table) + (top >> 22));
}

/// Lane @p L of @p from, @p between and @p to: the table's entries at the start of the coarse step @p phase is in, at
/// the fine step in its middle and at its end. The index is worked out on the ARM side and the values loaded straight
/// into the lanes. Multiplying j·stride by an odd number mod 256 only reorders a step count's entries, so the coarse
/// steps are still every other one of the fine ones
template <size_t L>
[[gnu::always_inline]] inline void load_step(Argon<float>& from, Argon<float>& between, Argon<float>& to,
                                             const float* table, uint32_t phase, const StepRead& read) {
	const uint32_t top = (read.multiplier * (phase & read.mask)) + read.offset;
	from = from.LoadToLane<L>(entry(table, top));
	between = between.LoadToLane<L>(entry(table, top + read.between));
	to = to.LoadToLane<L>(entry(table, top + read.next));
}

} // namespace detail

/// Render @p n samples of @p waveform, repeated at @p increment and cut into @p steps, into @p out, four at a time. It
/// writes on through n rounded up to 8, so a filter after it may read whole eights.
///
/// A step's number is the phase's top bits, and its entry that number's place in the order the note's multiplier reads
/// them, from the note's offset (StepRead). Between one step's entry and the next it's interpolated by the phase's bits
/// below the step. Fewer steps read every other step, then every fourth and so on, so a coarser waveform is the finer
/// one with every other step dropped, and a high note's is the same one with steps dropped.
///
/// That makes the crossfade from coarse to fine, by @p steps' blend, one read and not two: the coarse waveform, with
/// the middle of each step pulled towards the fine entry there by the blend, and less on either side, down to nothing
/// at the step's ends. So it morphs between neighbouring step counts and costs the same at every setting.
///
/// The samples past n carry the waveform on, for the filter only: the next block starts at sample n's phase.
inline void render_periodic(int32_t n, uint32_t increment, const Steps& steps,
                            const std::array<float, detail::kTableSize>& waveform, PitchedState& state, float* out) {
	const detail::StepRead read{steps, state};
	const auto shift = static_cast<int32_t>(steps.coarse); // brings the phase's bits below the step to the top
	const Argon<float> blend{steps.blend};
	const Argon<float> half{0.5f};
	const float* table = waveform.data();
	uint32_t phase = state.phase;
	Argon<uint32_t> phases = (Argon<uint32_t>{0u, 1u, 2u, 3u} * increment) + phase;
	const Argon<uint32_t> four_on{4u * increment};
	// Counted by `out` itself: the loop has no register to spare for an index
	for (const float* const stop = out + ((n + 7) & ~7); out < stop; out += 4) {
		Argon<float> from{0.f};
		Argon<float> between{0.f};
		Argon<float> to{0.f};
		detail::load_step<0>(from, between, to, table, phase, read);
		phase += increment;
		detail::load_step<1>(from, between, to, table, phase, read);
		phase += increment;
		detail::load_step<2>(from, between, to, table, phase, read);
		phase += increment;
		detail::load_step<3>(from, between, to, table, phase, read);
		phase += increment;
		const Argon<uint32_t> through = phases.ShiftLeft(shift);
		phases = phases + four_on;
		// 0 at the step's ends and 1 in its middle: as a signed number the way through climbs from 0 to 1, then goes on
		// from -1 back to 0
		const Argon<float> triangle = through.As<int32_t>().ConvertTo<float, 31>().Absolute();
		// How much of each entry past `from`. The coarse waveform is already halfway from `from` to `to` in the middle,
		// so what `between` adds comes off `to` by half
		const Argon<float> of_between = triangle * blend;
		const Argon<float> of_to = through.ConvertTo<float, 32>().MultiplySubtract(of_between, half);
		from.MultiplyAdd(between - from, of_between).MultiplyAdd(to - from, of_to).StoreTo(out);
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
