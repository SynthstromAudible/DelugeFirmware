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

/// A waveform: 256 entries, folded into 32 values and read by waveform_index(). They're in 128ths. 32 bytes is what a
/// NEON table lookup can hold in registers, so eight entries are read at once and none from memory
using Waveform = std::array<int8_t, 32>;

/// Which of a waveform's values @p entry, 0 to 255, is: the top 5 bits of entry + 2·entry², mod 256. That's every
/// number from 0 to 255 once, in a scattered order, so each value is read 8 times but the repeats don't line up. If
/// they did they'd be an echo within the period, heard as a comb filter
constexpr uint32_t waveform_index(uint32_t entry) {
	return ((entry + (2u * entry * entry)) & 0xFFu) >> 3;
}

/// The two sources' waveforms: source 0 reads the first, source 1 the second.
///
/// A note reads its steps from an offset (PitchedState::offset): 4 steps are the entries offset, offset + 64,
/// offset + 128 and offset + 192, and more steps every 32nd, 16th and so on from there. Entries 64 apart fold to values
/// 8 apart, and every 4 values 8 apart (a column below) add up to 0. So every set of steps a note can read does too,
/// from any offset, and cutting the period into fewer steps drops detail without leaving a DC offset.
///
/// The numbers come from contrib/analysis/tables/pitched_waveforms.py. They're random, picked out of 60000 as the ones
/// with the most even harmonics and the weakest echoes from 32 to 256 steps: most random picks leave some of the
/// 256's harmonics far louder than the rest
alignas(16) inline constexpr std::array<Waveform, 2> kWaveforms = {{
    // clang-format off
    { 53,  23, -31,  -9,  61,  23, -47, -69,
     -48, -57, -73, -61, -24,  24, 119,   0,
     -36,   1,  47,  74,  -2, -30, -67,  38,
      31,  33,  57,  -4, -35, -17,  -5,  31},
    {-32, -21,  12, -53,   5,  53,  38,  29,
      34,   6, -65,  64,  80,  38,   6,  18,
      44, -49,  42,  28, -82, -70, -74, -86,
     -46,  64,  11, -39,  -3, -21,  30,  39},
    // clang-format on
}};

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

/// How many steps a period is cut into: a crossfade from 2^coarse steps to 2^fine
struct Steps {
	uint32_t coarse; ///< b (steps_log2()) rounded down
	uint32_t fine;   ///< coarse + 1, held to kStepsLog2
	float blend;     ///< How much of the fine: b's fraction, from 0 up to (not including) 1
};

/// The most steps a period at @p increment (UQ32, as a float) may be cut into, as log2: of the period's samples,
/// 32 − log2(increment), so a step is about a sample at the shortest, held to kMinStepsLog2 up to kStepsLog2. Not
/// rounded to a whole power of 2: log2(increment) is read off its float's exponent and mantissa, a straight line within
/// each octave, so it falls smoothly as the pitch rises and a glide moves the steps smoothly too
[[gnu::always_inline]] inline Argon<float> most_steps_log2(Argon<float> increment) {
	const Argon<float> log2_increment = (increment.As<uint32_t>().ConvertTo<float>() * 0x1p-23f) - Argon<float>{127.f};
	return (Argon<float>{32.f} - log2_increment)
	    .Max(Argon<float>{static_cast<float>(kMinStepsLog2)})
	    .Min(Argon<float>{static_cast<float>(kStepsLog2)});
}

/// The steps for @p u, from 0 to 1, at @p increment, as log2: b. 0 is 4 steps (b = 2) and 1 the most the note can use
/// (b = its most_steps_log2()), with b = 2 + u·(most − 2) in between, so every note has the whole range. Below the
/// most, the finer of the two step counts crossfaded may step a little faster than a sample, by less than twice, and
/// only as much as b's fraction blends it in
[[gnu::always_inline]] inline Argon<float> steps_log2(Argon<float> u, Argon<float> increment) {
	const Argon<float> least{static_cast<float>(kMinStepsLog2)};
	return least.MultiplyAdd(u, most_steps_log2(increment) - least);
}

/// The step counts either side of 2^@p b (steps_log2()), and how far between them it is
[[gnu::always_inline]] inline Steps steps_for(Argon<float> b) {
	Argon<uint32_t> coarse = b.ConvertTo<uint32_t>();
	Argon<uint32_t> fine = (coarse + Argon<uint32_t>{1u}).Min(Argon<uint32_t>{kStepsLog2});
	Argon<float> blend = b - coarse.ConvertTo<float>();
	return {.coarse = coarse.GetLane<0>(), .fine = fine.GetLane<0>(), .blend = blend.GetLane<0>()};
}

/// The next random number from -2^23 up to (not including) 2^23: the generator's top 24 bits
inline int32_t next_signed24(PitchedState& s) {
	s.random *= 69069u;
	return static_cast<int32_t>(s.random) >> 8;
}

namespace detail {

/// How a note reads a waveform cut into coarse steps: step j is entry (multiplier·j·stride + offset) mod 256, the next
/// one multiplier·stride on, and the fine step between them half that. All are kept to 8 bits, which wrap at 256 by
/// themselves
struct StepRead {
	uint8_t mask;       ///< The bits of the phase's top byte that number its coarse step, its top ones: j·stride
	uint8_t multiplier; ///< The note's, odd
	uint8_t offset;     ///< The note's, 0 to 63
	uint8_t between;    ///< The entries from a coarse step to the fine one after it
	uint8_t next;       ///< The entries from a coarse step to the next

	StepRead(const Steps& steps, const PitchedState& state)
	    : mask{static_cast<uint8_t>(0xFF00u >> steps.coarse)}, multiplier{state.multiplier}, offset{state.offset},
	      between{static_cast<uint8_t>(state.multiplier << (kStepsLog2 - steps.fine))},
	      next{static_cast<uint8_t>(state.multiplier << (kStepsLog2 - steps.coarse))} {}
};

/// A waveform in four NEON registers, to look eight entries up in at once
struct WaveformRegisters {
	int8x8x4_t values;

	explicit WaveformRegisters(const Waveform& waveform)
	    : values{{vld1_s8(waveform.data()), vld1_s8(waveform.data() + 8), vld1_s8(waveform.data() + 16),
	              vld1_s8(waveform.data() + 24)}} {}

	/// The values of @p entries (waveform_index())
	[[gnu::always_inline]] ArgonHalf<int8_t> operator[](ArgonHalf<uint8_t> entries) const {
		const ArgonHalf<uint8_t> index = entries.MultiplyAdd(entries + entries, entries).ShiftRight<3>();
		return vtbl4_s8(values, index.As<int8_t>());
	}
};

} // namespace detail

/// Render @p n samples of @p waveform, repeated at @p increment and cut into @p steps, into @p out, eight at a time. It
/// writes on through n rounded up to 8, so a filter after it may read whole eights.
///
/// A step's number is the phase's top bits, and its entry that number's place in the order the note's multiplier reads
/// them, from the note's offset (StepRead). Between one step's entry and the next it's interpolated by the phase's bits
/// below the step. Fewer steps read every other step, then every fourth and so on, so a coarser waveform is the finer
/// one with every other step dropped, and a high note's is the same one with steps dropped. (Multiplying the steps'
/// numbers by an odd number mod 256 only reorders a step count's entries, so the coarse steps are still every other one
/// of the fine ones.)
///
/// That makes the crossfade from coarse to fine, by @p steps' blend, one read and not two: the coarse waveform, with
/// the middle of each step pulled towards the fine entry there by the blend, and less on either side, down to nothing
/// at the step's ends. So it morphs between neighbouring step counts and costs the same at every setting.
///
/// Everything but the phase is 16 bits or fewer, for eight samples to a register, and nothing goes through the ARM
/// side.
///
/// The samples past n carry the waveform on, for the filter only: the next block starts at sample n's phase.
inline void render_periodic(int32_t n, uint32_t increment, const Steps& steps, const Waveform& waveform,
                            PitchedState& state, float* out) {
	const detail::StepRead read{steps, state};
	const detail::WaveformRegisters values{waveform};
	const ArgonHalf<uint8_t> mask{read.mask};
	const ArgonHalf<uint8_t> multiplier{read.multiplier};
	const ArgonHalf<uint8_t> offset{read.offset};
	const ArgonHalf<uint8_t> to_between{read.between};
	const ArgonHalf<uint8_t> to_next{read.next};
	const auto shift = static_cast<int32_t>(steps.coarse); // brings the phase's bits below the step to the top
	const Argon<int16_t> blend{static_cast<int16_t>(steps.blend * 32768.f)}; // under 1, so under 32768
	Argon<uint32_t> phases = (Argon<uint32_t>{0u, 1u, 2u, 3u} * increment) + state.phase;
	const Argon<uint32_t> four_on{4u * increment};
	for (const float* const stop = out + ((n + 7) & ~7); out < stop; out += 8) {
		const Argon<uint32_t> later = phases + four_on;
		const auto top = Argon<uint16_t>::Combine(phases.ShiftRightNarrow<16>(), later.ShiftRightNarrow<16>());
		// How far through its step each sample is, a fraction of 16 bits
		const auto through = Argon<uint16_t>::Combine(phases.ShiftLeft(shift).ShiftRightNarrow<16>(),
		                                              later.ShiftLeft(shift).ShiftRightNarrow<16>());
		phases = later + four_on;

		const ArgonHalf<uint8_t> entries = offset.MultiplyAdd(top.ShiftRightNarrow<8>() & mask, multiplier);
		const ArgonHalf<int8_t> from = values[entries];
		const ArgonHalf<int8_t> between = values[entries + to_between];
		const ArgonHalf<int8_t> to = values[entries + to_next];

		// 0 at the step's ends and 1 in its middle: as a signed number the way through climbs from 0 to 1, then goes on
		// from -1 back to 0. (Saturated, as the middle is exactly -1)
		const Argon<int16_t> triangle = vqabsq_s16(through.As<int16_t>());
		// How much of each value past `from`. The coarse waveform is already halfway from `from` to `to` in the middle,
		// so what `between` adds comes off `to` by half
		const Argon<int16_t> of_between = triangle.MultiplyFixedQMax(blend);
		const Argon<int16_t> of_to = through.ShiftRight<1>().As<int16_t>() - of_between.ShiftRight<1>();
		// The values are up 7 bits, the most their differences have room for: 1 is 2^14
		const Argon<int16_t> start = vshll_n_s8(from, 7);
		const Argon<int16_t> sum = start
		                           + (Argon<int16_t>{vshll_n_s8(between, 7)} - start).MultiplyFixedQMax(of_between)
		                           + (Argon<int16_t>{vshll_n_s8(to, 7)} - start).MultiplyFixedQMax(of_to);
		sum.GetLow().Widen().ConvertTo<float, 14>().StoreTo(out);
		sum.GetHigh().Widen().ConvertTo<float, 14>().StoreTo(out + 4);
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
