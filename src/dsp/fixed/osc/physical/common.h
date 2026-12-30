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

#include "dsp/core/fast_math.h"
#include "dsp/core/neon_estimates.h"
#include <argon.hpp>
#include <array>
#include <bit>
#include <cstdint>

/// For a loop whose instructions are to stay in the order written. GCC's scheduler doesn't know the A9's
/// multiply-accumulates well enough: anything but another one waits about four cycles behind one
/// no associative math stops it putting more macs in by itself
#if defined(__GNUC__) && !defined(__clang__)
#define PHYSICAL_NO_REORDER                                                                                            \
	gnu::optimize("no-schedule-insns", "no-schedule-insns2", "no-associative-math", "no-tree-ter")
#else
#define PHYSICAL_NO_REORDER
#endif

namespace deluge::dsp::fixed::physical {

/// The least stretch that moves a resonator's pitch: a cent sharp. Anything under it is left at pitch
/// (part.cpp's stretched_increment()).
inline constexpr float kStretchFloor = 0.000578f;

/// 2^x for one value, in NEON so it doesn't wait on the VFP's flags
[[gnu::always_inline]] inline float exp2_lane(float x) {
	Argon<float> result = fast_exp2(Argon<float>{x});
	return result.GetLane<0>();
}

/// @p x held to @p low .. @p high, by NEON's max then min, so it doesn't wait on a VFP compare as std::clamp would; on
/// the A9 NEON flushes a denormal to 0
[[gnu::always_inline]] inline float clamp_lane(float x, float low, float high) {
	return Argon<float>{x}.Max(Argon<float>{low}).Min(Argon<float>{high}).GetLane<0>();
}

/// @p x held to at most @p high, by NEON's min, so it doesn't wait on a VFP compare as std::min would; on the A9 NEON
/// flushes a denormal to 0
[[gnu::always_inline]] inline float min_lane(float x, float high) {
	return Argon<float>{x}.Min(Argon<float>{high}).GetLane<0>();
}

/// Whether @p a and @p b have the same bits, a cache key's test that it holds the value it was worked out from, by an
/// integer compare that doesn't wait on the VFP's flags as == would: unlike ==, it tells −0 from 0 and matches a NaN
/// with itself
[[gnu::always_inline]] inline bool same_bits(float a, float b) {
	return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
}

/// Whether @p x is below 0 as < 0 decides for any number, by its sign bit with ±0 left out so it doesn't wait on the
/// VFP's flags: −0 is not below 0, as < has it, but a NaN with its sign bit set counts as below
[[gnu::always_inline]] inline bool is_negative_bits(float x) {
	return std::bit_cast<uint32_t>(x) > 0x80000000u;
}

/// Whether @p x is above 0, by its bits as a signed integer, so it doesn't wait on the VFP's flags as > 0 would and no
/// NEON flush can make a denormal 0: it is > 0 for every number, denormals included, −0 is not above 0, and a NaN
/// with its sign bit clear counts as above
[[gnu::always_inline]] inline bool is_positive_bits(float x) {
	return static_cast<int32_t>(std::bit_cast<uint32_t>(x)) > 0;
}

/// Whether @p x is @p value bit for bit, by an integer compare that doesn't wait on the VFP's flags as == would, and
/// for a @p value that's a number other than 0 decides as == does for every @p x, a NaN included
[[gnu::always_inline]] inline bool is_bits(float x, float value) {
	return std::bit_cast<uint32_t>(x) == std::bit_cast<uint32_t>(value);
}

/// Whether @p x is 0 or −0, as == 0 decides, by its bits less the sign so it doesn't wait on the VFP's flags
[[gnu::always_inline]] inline bool is_zero_bits(float x) {
	return (std::bit_cast<uint32_t>(x) << 1) == 0;
}

/// @p a times lane @p kLane of @p lanes, plus @p acc using the by lane instruction.
/// otherwise GCC moves an odd lane through a core register which stalls the A9
template <int kLane>
[[gnu::always_inline]] inline Argon<float> multiply_add_lane(Argon<float> acc, Argon<float> a, ArgonHalf<float> lanes) {
#if defined(__arm__)
	return vmlaq_lane_f32(static_cast<float32x4_t>(acc), static_cast<float32x4_t>(a), static_cast<float32x2_t>(lanes),
	                      kLane);
#else
	return acc.MultiplyAdd(a, lanes.GetLane<kLane>());
#endif
}

/// @p a times lane @p kLane of @p lanes, as multiply_add_lane() takes it
template <int kLane>
[[gnu::always_inline]] inline Argon<float> multiply_lane(Argon<float> a, ArgonHalf<float> lanes) {
#if defined(__arm__)
	return vmulq_lane_f32(static_cast<float32x4_t>(a), static_cast<float32x2_t>(lanes), kLane);
#else
	return a.Multiply(lanes.GetLane<kLane>());
#endif
}

/// @p x, worked out where it's written: a product GCC can't fuse into a later sum, which would leave the other product
/// of that sum to be worked out first, or move
[[gnu::always_inline]] inline Argon<float> in_place(Argon<float> x) {
#if defined(__arm__)
	float32x4_t held = x;
	asm("" : "+w"(held));
	return held;
#else
	return x;
#endif
}

/// 1 / @p x, by NEON's estimate and two Newton steps, so it doesn't hold the A9 up as a VFP divide would
[[gnu::always_inline]] inline float reciprocal_lane(float x) {
	return neon::reciprocal<2>(Argon<float>{x}).GetLane<0>();
}

/// 1 / 1 to 1 / 32, for what steps across a block every four samples: 32 fours are the longest block's (part.cpp
/// asserts it). A reciprocal takes the A9 nearly 40 cycles
inline constexpr std::array<float, 33> kOneOver = [] {
	std::array<float, 33> over{};
	for (size_t i = 1; i < over.size(); i++) {
		over[i] = 1.f / static_cast<float>(i);
	}
	return over;
}();

/// 1 / the fours in a block of @p n samples (n > 0), a last few counted as four
[[gnu::always_inline]] inline float over_fours(int32_t n) {
	return kOneOver[static_cast<uint32_t>(n + 3) / 4];
}

/// A resonator's output level across a block (SourceSetup::level). The four samples [4k, 4k + 4) are scaled by
/// start + step·(k + 1), so the four holding the block's last sample are at its target, as string.h's string_glide()
/// steps a string's taps
struct OutputLevel {
	float start; ///< The level the block steps on from: the last block's target
	float step;  ///< What the level moves by every four samples
};

/// The level stepping from @p from to @p to over a block of @p n samples (n > 0). A @p from below 0, a source's first
/// block, starts at @p to. The step is exactly 0 when it starts at @p to
[[gnu::always_inline]] inline OutputLevel ramp_level(float from, float to, int32_t n) {
	const float start = is_negative_bits(from) ? to : from;
	return {.start = start, .step = (to - start) * over_fours(n)};
}

/// This is max(abs(x)) but fast for floats. The A9 float compare is weirdly slow. Clears the sign via
/// shift and then does int compares on the bits. Floats are monotonic when read as ints so this works fine
/// please don't judge
struct Loudest {
	Argon<uint32_t> most{0U};

	[[gnu::always_inline]] void take(Argon<float> y) { most = most.Max(y.As<uint32_t>() << 1); }
	[[gnu::always_inline]] void take(Argon<float> a, Argon<float> b, Argon<float> c, Argon<float> d) {
		const Argon<uint32_t> a2 = a.As<uint32_t>() << 1;
		const Argon<uint32_t> b2 = b.As<uint32_t>() << 1;
		const Argon<uint32_t> c2 = c.As<uint32_t>() << 1;
		const Argon<uint32_t> d2 = d.As<uint32_t>() << 1;
		const Argon<uint32_t> ab = a2.Max(b2);
		const Argon<uint32_t> cd = c2.Max(d2);
		most = most.Max(ab).Max(cd);
	}
	[[gnu::always_inline]] float size() const {
		ArgonHalf<uint32_t> half = most.GetLow().PairwiseMax(most.GetHigh());
		half = half.PairwiseMax(half);
		return std::bit_cast<float>(half.GetLane<0>() >> 1);
	}
};

/// Add @p n samples of a resonator's own, @p from (full scale 1), into @p out (Q31), scaled by @p level. Return the
/// loudest sample's size before scaling. It works on through @p n rounded up to 8 so both need room. @p from's samples
/// past n must be zeros
[[gnu::noinline, PHYSICAL_NO_REORDER]] inline float add_output(int32_t* out, int32_t n, const OutputLevel& level,
                                                               const float* from) {
	// The level for each four of an eight, in a lane each
	ArgonHalf<float> scale = ArgonHalf<float>{level.start} + (ArgonHalf<float>{1.f, 2.f} * level.step);
	const ArgonHalf<float> step{2.f * level.step};
	Loudest loudest;
	// Sixteen at a time, as each of a four's steps waits on the last
	int32_t left = n;
	for (; left > 8; left -= 16, out += 16, from += 16) {
		const Argon<float> x1 = Argon<float>::Load(from);
		const Argon<float> x2 = Argon<float>::Load(from + 4);
		const Argon<float> x3 = Argon<float>::Load(from + 8);
		const Argon<float> x4 = Argon<float>::Load(from + 12);
		const ArgonHalf<float> next_scale = scale + step;
		loudest.take(x1, x2, x3, x4);
		const Argon<float> y1 = multiply_lane<0>(x1, scale);
		const Argon<float> y2 = multiply_lane<1>(x2, scale);
		const Argon<float> y3 = multiply_lane<0>(x3, next_scale);
		const Argon<float> y4 = multiply_lane<1>(x4, next_scale);
		const Argon<int32_t> q1 = y1.ConvertTo<int32_t, 31>(); // saturates
		const Argon<int32_t> q2 = y2.ConvertTo<int32_t, 31>();
		const Argon<int32_t> there1 = Argon<int32_t>::Load(out);
		const Argon<int32_t> there2 = Argon<int32_t>::Load(out + 4);
		const Argon<int32_t> q3 = y3.ConvertTo<int32_t, 31>();
		const Argon<int32_t> q4 = y4.ConvertTo<int32_t, 31>();
		const Argon<int32_t> there3 = Argon<int32_t>::Load(out + 8);
		const Argon<int32_t> there4 = Argon<int32_t>::Load(out + 12);
		scale = next_scale + step;
		const Argon<int32_t> sum1 = there1.AddSaturate(q1);
		const Argon<int32_t> sum2 = there2.AddSaturate(q2);
		const Argon<int32_t> sum3 = there3.AddSaturate(q3);
		const Argon<int32_t> sum4 = there4.AddSaturate(q4);
		sum1.StoreTo(out);
		sum2.StoreTo(out + 4);
		sum3.StoreTo(out + 8);
		sum4.StoreTo(out + 12);
	}
	if (left > 0) {
		const Argon<float> x1 = Argon<float>::Load(from);
		const Argon<float> x2 = Argon<float>::Load(from + 4);
		loudest.take(x1);
		loudest.take(x2);
		const Argon<int32_t> q1 = multiply_lane<0>(x1, scale).ConvertTo<int32_t, 31>();
		const Argon<int32_t> q2 = multiply_lane<1>(x2, scale).ConvertTo<int32_t, 31>();
		Argon<int32_t>::Load(out).AddSaturate(q1).StoreTo(out);
		Argon<int32_t>::Load(out + 4).AddSaturate(q2).StoreTo(out + 4);
	}
	return loudest.size();
}

/// The longest T60's decay rate, undamped: log2(1000) over 8 s in samples. It is decay_rate()'s rate at no damping,
/// near enough. decay_rate() holds the damping to at least 1e-12, which is 1e-6 up the menu, so its rate there is about
/// 2^(4e-6) times this
inline constexpr float kLongestDecayRate = 9.96578428f / (8.f * 44100.f);

/// The menu's 0 to 1 that a square-law @p level came from: its square root. @p level is held to 1e-12 .. 1 first. It's
/// NEON's estimate and a Newton step, so it doesn't hold the A9 up as std::sqrt would
[[gnu::always_inline]] inline Argon<float> menu_of(Argon<float> level) {
	const Argon<float> held = level.Max(Argon<float>{1e-12f}).Min(Argon<float>{1.f});
	return held * neon::reciprocal_sqrt<1>(held);
}
[[gnu::always_inline]] inline float menu_of(float level) {
	return menu_of(Argon<float>{level}).GetLane<0>();
}

/// A resonator's damping (its colour: 0 to 1 across its menu, a square law, as a level's) as log2(1000) / (T60 in
/// samples). Undamped it rings for 8 s, fully damped for 0.5 s: an octave shorter every 50 / 4 of the menu
[[gnu::always_inline]] inline float decay_rate(float damping) {
	Argon<float> rate = fast_exp2(Argon<float>{menu_of(damping)} * 4.f) * kLongestDecayRate;
	return rate.GetLane<0>();
}

} // namespace deluge::dsp::fixed::physical