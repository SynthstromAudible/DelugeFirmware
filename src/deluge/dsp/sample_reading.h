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

#include "definitions_cxx.hpp"
#include "dsp/interpolate/interpolate.h"
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cstdint>

/// Reads sample data of 2, 3 or 4 bytes per value several values at a time, and adds it to a Q31 buffer.
///
/// A "position" points where the firmware's play positions do: to where the 32-bit word would start that has the value
/// in its top bytes, which is (4 - byteDepth) bytes before the value. These may read up to 16 bytes past the last value
/// asked for, for which there's room after the data in every Cluster.
namespace deluge::dsp::sample_reading {

constexpr uint32_t kPhaseMask = (1 << 24) - 1;
constexpr uint8_t kNone = 0xFF; // Out of range for a table lookup, so gives 0

/// The four values from pos on, in the order they're in memory, as Q31
template <int32_t byteDepth>
[[gnu::always_inline]] inline Argon<int32_t> loadFour(char const* pos) {
	auto const* bytes = reinterpret_cast<uint8_t const*>(pos);
	if constexpr (byteDepth == 2) {
		return ArgonHalf<uint8_t>::Load(bytes + 2).template As<int16_t>().template ShiftLeftLong<16>();
	}
	else if constexpr (byteDepth == 3) {
		const ArgonHalf<uint8_t> spread{kNone, 1, 2, 3, kNone, 4, 5, 6};
		return Argon<uint8_t>{ArgonHalf<uint8_t>::Load(bytes).TableLookup(spread),
		                      ArgonHalf<uint8_t>::Load(bytes + 6).TableLookup(spread)}
		    .template As<int32_t>();
	}
	else {
		return Argon<uint8_t>::Load(bytes).template As<int32_t>();
	}
}

/// Just the top 16 bits of the same, which is all that gets interpolated
template <int32_t byteDepth>
[[gnu::always_inline]] inline ArgonHalf<int16_t> loadFourTops(char const* pos) {
	auto const* bytes = reinterpret_cast<uint8_t const*>(pos);
	if constexpr (byteDepth == 2) {
		return ArgonHalf<uint8_t>::Load(bytes + 2).template As<int16_t>();
	}
	else if constexpr (byteDepth == 3) {
		const ArgonHalf<uint8_t> firstThree{0, 1, 3, 4, 6, 7, kNone, kNone};
		const ArgonHalf<uint8_t> last{kNone, kNone, kNone, kNone, kNone, kNone, 6, 7};
		return ArgonHalf<uint8_t>::Load(bytes + 2)
		    .TableLookup(firstThree)
		    .TableExtension(ArgonHalf<uint8_t>::Load(bytes + 5), last)
		    .template As<int16_t>();
	}
	else {
		return Argon<uint8_t>::Load(bytes).template As<int32_t>().template ShiftRightNarrow<16>();
	}
}

/// A level that's stepped before each frame. Unsigned, so that wrapping is defined
class Level {
public:
	[[gnu::always_inline]] Level(int32_t from, int32_t increment)
	    : next_{static_cast<uint32_t>(from) + static_cast<uint32_t>(increment)},
	      increment_{static_cast<uint32_t>(increment)},
	      levels_{next_, next_ + increment_, next_ + 2 * increment_, next_ + 3 * increment_}, step_{4 * increment_} {}

	[[gnu::always_inline]] Argon<int32_t> nextFour() {
		const auto now = levels_;
		levels_ = levels_ + step_;
		return now.template As<int32_t>();
	}

private:
	uint32_t next_;
	uint32_t increment_;
	Argon<uint32_t> levels_;
	Argon<uint32_t> step_;
};

[[gnu::always_inline]] inline void addAtLevel(int32_t* out, Argon<int32_t> values, Argon<int32_t> levels) {
	Argon<int32_t>::Load(out).template ShiftRightAccumulate<1>(values.MultiplyFixedQMax(levels)).StoreTo(out);
}

/// Adds four frames, given as interleaved values if stereo, to the output
template <int32_t channels, int32_t channelsOut>
[[gnu::always_inline]] inline void addFrames(int32_t* out, Argon<int32_t> first, Argon<int32_t> second,
                                             Argon<int32_t> levels) {
	if constexpr (channels == 1) {
		addAtLevel(out, first, levels);
	}
	else if constexpr (channelsOut == 1) {
		const auto [left, right] = argon::unzip(first, second);
		addAtLevel(out, left.template ShiftRight<1>() + right.template ShiftRight<1>(), levels);
	}
	else {
		const auto [levelsFirst, levelsSecond] = argon::zip(levels, levels);
		addAtLevel(out, first, levelsFirst);
		addAtLevel(out + 4, second, levelsSecond);
	}
}

/// Runs body for each four frames, with where to add them. If fewer are left at the end, that's to a buffer, and only
/// those that were wanted get copied.
template <int32_t channelsOut, typename Body>
[[gnu::always_inline]] inline void forEachFourFrames(int32_t* out, int32_t frames, Body body) {
	for (; frames >= 4; frames -= 4) {
		body(out);
		out += 4 * channelsOut;
	}
	if (frames > 0) {
		alignas(16) std::array<int32_t, 4 * channelsOut> rest{};
		for (int32_t i = 0; i < frames * channelsOut; i++) {
			rest[i] = out[i];
		}
		body(rest.data());
		for (int32_t i = 0; i < frames * channelsOut; i++) {
			out[i] = rest[i];
		}
	}
}

/// Adds frames as they are, without interpolation. Returns the position after them.
template <int32_t byteDepth, int32_t channels, int32_t channelsOut, bool reversed>
[[gnu::noinline]] char* readNative(char* pos, int32_t* __restrict__ out, int32_t frames, int32_t level,
                                   int32_t levelIncrement) {
	constexpr int32_t kFrameBytes = byteDepth * channels;
	constexpr int32_t kJump = reversed ? -kFrameBytes : kFrameBytes;
	char const* from = pos;
	Level levels{level, levelIncrement};
	forEachFourFrames<channelsOut>(out, frames, [&](int32_t* to) __attribute__((always_inline)) {
		Argon<int32_t> first;
		Argon<int32_t> second;
		if constexpr (channels == 1) {
			first = loadFour<byteDepth>(reversed ? from - 3 * kFrameBytes : from);
			if constexpr (reversed) {
				first = first.Reverse();
			}
		}
		else if constexpr (reversed) {
			// Backwards, but with left still before right
			const auto swapFrames = [](Argon<int32_t> v) __attribute__((always_inline)) {
				return Argon<int32_t>{v.GetHigh(), v.GetLow()};
			};
			first = swapFrames(loadFour<byteDepth>(from - kFrameBytes));
			second = swapFrames(loadFour<byteDepth>(from - 3 * kFrameBytes));
		}
		else {
			first = loadFour<byteDepth>(from);
			second = loadFour<byteDepth>(from + 2 * kFrameBytes);
		}
		from += 4 * kJump;
		addFrames<channels, channelsOut>(to, first, second, levels.nextFour());
	});
	return pos + frames * kJump;
}

/// Where an interpolating read has got to
struct ResampleState {
	char* pos;      ///< The next frame to go into the interpolator's history
	uint32_t phase; ///< How far through the interpolator's history we are towards its newer half, out of 1 << 24
};

constexpr int32_t kTaps = kInterpolationMaxNumSamples;
/// How many frames are gathered at a time to do sinc interpolation from
constexpr int32_t kMaxFramesGathered = 128;

/// The frames to interpolate between, newest first, as that's how the kernels are applied
template <int32_t channels>
struct GatheredFrames {
	static constexpr int32_t kHistoryAt = kMaxFramesGathered + 4;
	alignas(16) std::array<std::array<int16_t, kHistoryAt + kTaps>, channels> values;
};

/// Reads more frames in ahead of the history. Returns the position after them
template <int32_t byteDepth, int32_t channels, bool reversed>
[[gnu::noinline]] char* gatherFrames(char* pos, GatheredFrames<channels>& gathered, int32_t frames) {
	constexpr int32_t kFrameBytes = byteDepth * channels;
	constexpr int32_t kJump = reversed ? -kFrameBytes : kFrameBytes;
	char const* from = reversed ? pos - 3 * kFrameBytes : pos;
	int16_t* leftTo = &gathered.values[0][gathered.kHistoryAt];
	int16_t* rightTo = &gathered.values[channels - 1][gathered.kHistoryAt];
	const auto store = [](int16_t*& to, ArgonHalf<int16_t> four) __attribute__((always_inline)) {
		to -= 4;
		// Going forwards, the newest is last in memory
		(reversed ? four : four.Reverse()).StoreTo(to);
	};
	for (int32_t framesLeft = frames; framesLeft > 0; framesLeft -= 4) {
		if constexpr (channels == 1) {
			store(leftTo, loadFourTops<byteDepth>(from));
		}
		else {
			const auto [left, right] =
			    argon::unzip(loadFourTops<byteDepth>(from), loadFourTops<byteDepth>(from + 2 * kFrameBytes));
			store(leftTo, left);
			store(rightTo, right);
		}
		from += 4 * kJump;
	}
	return pos + frames * kJump;
}

/// Does windowed sinc interpolation into results: interleaved if stereo, and not at any level yet. Returns where the
/// newest frame used by the last of them is
template <int32_t channels>
[[gnu::noinline]] int32_t interpolateFrames(GatheredFrames<channels> const& gathered, int32_t* __restrict__ results,
                                            int32_t frames, uint32_t& phaseNow, uint32_t phaseIncrement, bool jumpFirst,
                                            int32_t whichKernel) {
	int32_t newest = gathered.kHistoryAt;
	uint32_t phase = phaseNow - (jumpFirst ? 0 : phaseIncrement); // Gets added again below, and any borrow with it
	auto const* kernels = windowedSincKernel[whichKernel];
	for (int32_t i = 0; i < frames; i++) {
		phase += phaseIncrement;
		newest -= static_cast<int32_t>(phase >> 24);
		phase &= kPhaseMask;

		// Linearly interpolate between two of the kernels
		auto const* kernel = kernels[phase >> 20];
		const auto strength = static_cast<int16_t>((phase >> 5) & 0x7FFF);
		const auto kernelBetween = [&](int32_t tap) __attribute__((always_inline)) {
			const auto here = Argon<int16_t>::Load(&kernel[tap]);
			const auto next = Argon<int16_t>::Load(&kernel[kTaps + tap]);
			return Argon<int16_t>{here + (next - here).MultiplyFixedQMax(strength)};
		};
		const auto newerTaps = kernelBetween(0);
		const auto olderTaps = kernelBetween(8);
		const auto apply = [&](int32_t channel) __attribute__((always_inline)) {
			const auto newer = Argon<int16_t>::Load(&gathered.values[channel][newest]);
			const auto older = Argon<int16_t>::Load(&gathered.values[channel][newest + 8]);
			Argon<int32_t> sum = newerTaps.GetLow().MultiplyLong(newer.GetLow());
			sum = sum.MultiplyAddLong(newerTaps.GetHigh(), newer.GetHigh());
			sum = sum.MultiplyAddLong(olderTaps.GetLow(), older.GetLow());
			sum = sum.MultiplyAddLong(olderTaps.GetHigh(), older.GetHigh());
			return ArgonHalf<int32_t>{sum.GetLow() + sum.GetHigh()};
		};
		if constexpr (channels == 1) {
			const auto sums = apply(0);
			ArgonHalf<int32_t>{sums.PairwiseAdd(sums)}.template StoreLaneTo<0>(&results[i]);
		}
		else {
			const auto left = apply(0);
			left.PairwiseAdd(apply(1)).StoreTo(&results[2 * i]);
		}
	}

	phaseNow = phase;
	return newest;
}

/// Sinc interpolates as many frames as it can in one go, up to those asked for, and returns how many that was. For the
/// results, see interpolateFrames(). phaseIncrement has to be less than kMaxFramesGathered << 24. If !jumpFirst, the
/// first frame out is at the phase we're at already.
template <int32_t byteDepth, int32_t channels, bool reversed>
[[gnu::always_inline]] inline int32_t readSinc(ResampleState& state, Interpolator& interpolator, int32_t* results,
                                               int32_t frames, uint32_t phaseIncrement, bool jumpFirst,
                                               int32_t whichKernel) {
	int32_t jumps = frames - (jumpFirst ? 0 : 1);
	int32_t framesIn = (static_cast<uint64_t>(phaseIncrement) * jumps + state.phase) >> 24;
	if (framesIn > kMaxFramesGathered) {
		jumps = ((static_cast<uint32_t>(kMaxFramesGathered) << 24) - 1 - state.phase) / phaseIncrement;
		framesIn = (static_cast<uint64_t>(phaseIncrement) * jumps + state.phase) >> 24;
		frames = jumps + (jumpFirst ? 0 : 1);
	}

	GatheredFrames<channels> gathered;
	auto& values = gathered.values;
	interpolator.copyLatestTo(&values[0][gathered.kHistoryAt],
	                          channels == 2 ? &values[channels - 1][gathered.kHistoryAt] : nullptr);
	state.pos = gatherFrames<byteDepth, channels, reversed>(state.pos, gathered, framesIn);
	const int32_t newest =
	    interpolateFrames<channels>(gathered, results, frames, state.phase, phaseIncrement, jumpFirst, whichKernel);
	interpolator.setLatest(&values[0][newest], channels == 2 ? &values[channels - 1][newest] : nullptr);
	return frames;
}

/// Adds frames that are already Q31. They can go up to three past the end of the results
template <int32_t channels, int32_t channelsOut>
[[gnu::noinline]] void addResults(int32_t const* results, int32_t* __restrict__ out, int32_t frames, int32_t level,
                                  int32_t levelIncrement) {
	Level levels{level, levelIncrement};
	forEachFourFrames<channelsOut>(out, frames, [&](int32_t* to) __attribute__((always_inline)) {
		const auto first = Argon<int32_t>::Load(results);
		const auto second = (channels == 2) ? Argon<int32_t>::Load(results + 4) : first;
		results += 4 * channels;
		addFrames<channels, channelsOut>(to, first, second, levels.nextFour());
	});
}

/// Writes values as kCacheByteDepth bytes each. May write up to five bytes past them. Returns where the next would go
[[gnu::noinline]] inline char* writeToCache(char* pos, int32_t const* values, int32_t numValues) {
	static_assert(kCacheByteDepth == 3);
	const ArgonHalf<uint8_t> pack{1, 2, 3, 5, 6, 7, kNone, kNone};
	for (int32_t i = 0; i < numValues; i += 2) {
		auto two = ArgonHalf<uint8_t>::Load(reinterpret_cast<uint8_t const*>(&values[i]));
		two.TableLookup(pack).StoreTo(reinterpret_cast<uint8_t*>(pos + i * kCacheByteDepth));
	}
	return pos + numValues * kCacheByteDepth;
}

} // namespace deluge::dsp::sample_reading
