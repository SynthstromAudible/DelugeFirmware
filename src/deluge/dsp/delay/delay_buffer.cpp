/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "dsp/delay/delay_buffer.h"
#include "dsp/stereo_sample.h"
#include "mem_functions.h"
#include "memory/memory_allocator_interface.h"
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <cmath>
#include <optional>

// Returns error status
Error DelayBuffer::init(uint32_t rate, uint32_t failIfThisSize, bool includeExtraSpace) {

	// Uart::println("init buffer");
	auto [size, make_precise] = getIdealBufferSizeFromRate(rate);

	native_rate_ = rate;
	size_ = size;

	// Uart::print("buffer size_: ");
	// Uart::println(size_);

	if (size_ == failIfThisSize) {
		return Error::UNSPECIFIED;
	}

	if (make_precise) {
		makeNativeRatePrecise();
	}

	sizeIncludingExtra = size_ + (includeExtraSpace ? delaySpaceBetweenReadAndWrite : 0);

	start_ = (StereoSample*)allocLowSpeed(sizeIncludingExtra * sizeof(StereoSample));

	if (start_ == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}

	end_ = start_ + sizeIncludingExtra;
	clear();
	return Error::NONE;
}

void DelayBuffer::clear() {
	memset(start_, 0, sizeof(StereoSample) * (delaySpaceBetweenReadAndWrite + 2));
	current_ = start_ + delaySpaceBetweenReadAndWrite;
	resample_config_ = std::nullopt;
}

std::pair<int32_t, bool> DelayBuffer::getIdealBufferSizeFromRate(uint32_t newRate) {
	int32_t buffer_size = (uint64_t)kNeutralSize * kMaxSampleValue / newRate;

	bool clamped = false;

	if (buffer_size > kMaxSize) {
		buffer_size = kMaxSize;
		clamped = true;
	}

	if (buffer_size < kMinSize) {
		buffer_size = kMinSize;
		clamped = true;
	}

	return std::make_pair(buffer_size, clamped);
}

void DelayBuffer::makeNativeRatePrecise() {
	native_rate_ = round((double)kNeutralSize * (double)kMaxSampleValue / (double)size_);
}

void DelayBuffer::makeNativeRatePreciseRelativeToOtherBuffer(const DelayBuffer& otherBuffer) {
	double otherBufferAmountTooFast =
	    (double)otherBuffer.native_rate_ * (double)otherBuffer.size_ / ((double)kNeutralSize * (double)kMaxSampleValue);
	native_rate_ = round((double)kNeutralSize * (double)kMaxSampleValue * otherBufferAmountTooFast / (double)size_);
}

void DelayBuffer::discard() {
	if (start_ != nullptr) {
		delugeDealloc(start_);
		start_ = nullptr;
	}
}

void DelayBuffer::setupResample() {
	// Prep for resample
	longPos = 0;
	lastShortPos = 0;

	// Because we're switching from direct writing to writing in "triangles", we need to adjust the data we last
	// wrote directly so that it meshes with the upcoming triangles. Assuming that the delay rate has only
	// changed slightly at this stage, this is as simple as removing a quarter of the last written value, and
	// putting that removed quarter where the "next" write-pos is. That's because the triangles are 4 samples
	// wide total (2 samples either side)
	StereoSample* writePos = current_ - delaySpaceBetweenReadAndWrite;
	while (writePos < start_) {
		writePos += sizeIncludingExtra;
	}

	StereoSample* writePosPlusOne = writePos + 1;
	while (writePosPlusOne >= end_) {
		writePosPlusOne -= sizeIncludingExtra;
	}

	writePosPlusOne->l = writePos->l >> 2;
	writePosPlusOne->r = writePos->r >> 2;

	writePos->l -= writePosPlusOne->l;
	writePos->r -= writePosPlusOne->r;
}

void DelayBuffer::setupForRender(int32_t rate) {
	if (!resampling()) {
		if (rate == native_rate_ || start_ == nullptr) {
			// Can't/won't resample if the rate is native or the buffer is discarded
			return;
		}

		// Resample _only_ if rate is not native and we have a valid buffer
		setupResample();
	}

	uint32_t actualSpinRate;
	uint32_t spinRateForSpedUpWriting;
	uint32_t divideByRate;
	uint32_t rateMultiple;
	uint32_t writeSizeAdjustment;

	actualSpinRate = (uint64_t)((double)((uint64_t)rate << 24) / (double)native_rate_); // 1 is represented as 16777216
	divideByRate = (uint32_t)((double)0xFFFFFFFF / (double)(actualSpinRate >> 8));      // 1 is represented as 65536

	// If buffer spinning slow
	if (actualSpinRate < kMaxSampleValue) {

		uint32_t timesSlowerRead = divideByRate >> 16;

		// This seems to be the best option. speedMultiple is set to the smallest multiple of delay.speed which is
		// greater than 65536. Means the "triangles" link up, and are at least as wide as a frame of the write
		// buffer. Does that make sense?
		rateMultiple = (actualSpinRate >> 8) * (timesSlowerRead + 1);

		// This was tricky to work out. Needs to go up with delay.speed because this means less "density". And
		// squarely down with writeRateMultiple because more of that means more "triangle area", or more stuff
		// written each time.
		// uint32_t delayWriteSizeAdjustment2 = (((uint32_t)delay.speed << 16) / (((uint32_t)(speedMultiple >> 2) *
		// (uint32_t)(speedMultiple >> 2)) >> 11));

		// Equivalent to one order of magnitude bigger than the above line
		writeSizeAdjustment = (uint32_t)((double)0xFFFFFFFF / (double)(rateMultiple * (timesSlowerRead + 1)));
	}

	// If buffer spinning fast
	else {

		// First, let's limit sped up writing to only work perfectly up to 8x speed, for safety (writing faster
		// takes longer). No need to adjust divideByRate to compensate - it's going to sound shoddy anyway
		spinRateForSpedUpWriting = std::min(actualSpinRate, (uint32_t)kMaxSampleValue * 8);

		// We want to squirt the most juice right at the "main" write pos - but we want to spread it wider too.
		// A basic version of this would involve the triangle's base being as wide as 2 samples if we were writing
		// at the native sample rate. However I've stretched the triangle twice as wide so that at the native sample
		// rate it's the same width as the slowed-down algorithm below, so there's no click when switching between
		// the two. This does mean we lose half the bandwidth. That's done with the following 2 lines of code, and
		// the fact that the actual writes below are <<3 instead of <<4.

		spinRateForSpedUpWriting <<= 1;
		// We may change this because sped up writing is the only thing it'll be used for
		divideByRate >>= 1;
	}
	resample_config_ = DelayBuffer::ResampleConfig{
	    .actualSpinRate = actualSpinRate,
	    .spinRateForSpedUpWriting = spinRateForSpedUpWriting,
	    .divideByRate = divideByRate,
	    .rateMultiple = rateMultiple,
	    .writeSizeAdjustment = writeSizeAdjustment,
	};
}

bool DelayBuffer::clearAndReadNative(std::span<StereoSample> output) {
	StereoSample* pos = current_;
	bool wrapped = false;
	auto sample = output.begin();
	while (sample != output.end()) {
		// Moving on can't wrap until the last sample of the buffer, so read up to there without checking
		auto runEnd = sample + std::min(output.end() - sample, end_ - 1 - pos);
		for (; sample != runEnd; sample++) {
			*pos = {0, 0};
			*sample = *++pos;
		}
		if (sample != output.end()) {
			*pos = {0, 0};
			pos = start_;
			wrapped = true;
			*sample++ = *pos;
		}
	}
	current_ = pos;
	return wrapped;
}

size_t DelayBuffer::samplesWithinMove(size_t numSamples, ptrdiff_t maxMove) const {
	// One of the moves is kept back for the fraction of a sample we're already part way through
	if (maxMove < 2) {
		return 0;
	}
	uint32_t spinRate = resample_config_->actualSpinRate;
	if (((uint64_t)spinRate * numSamples) >> 24 < (uint32_t)maxMove) {
		return numSamples;
	}
	// And another for this rounding
	return std::min<size_t>(numSamples, (float)(maxMove - 2) * (float)kMaxSampleValue / (float)spinRate);
}

bool DelayBuffer::clearAndReadResampled(std::span<StereoSample> output) {
	bool wrapped = false;
	const uint32_t spinRate = resample_config_->actualSpinRate;
	StereoSample* out = output.data();
	StereoSample* const outEnd = out + output.size();

	while (out != outEnd) {
		// Both samples being interpolated have to be before the end of the buffer
		size_t numSamples = samplesWithinMove(outEnd - out, end_ - 2 - current_);

		// Near the wrap: one careful sample
		if (numSamples == 0) {
			int32_t strength2 = advance([&] { wrapped = clearAndMoveOn() || wrapped; });
			int32_t strength1 = 65536 - strength2;
			const StereoSample* next = (current_ + 1 == end_) ? start_ : current_ + 1;
			out->l = (multiply_32x32_rshift32(current_->l, strength1 << 14)
			          + multiply_32x32_rshift32(next->l, strength2 << 14))
			         << 2;
			out->r = (multiply_32x32_rshift32(current_->r, strength1 << 14)
			          + multiply_32x32_rshift32(next->r, strength2 << 14))
			         << 2;
			out++;
			continue;
		}

		StereoSample* pos = current_;
		uint32_t phase = longPos & (kMaxSampleValue - 1);
		// MultiplyFixedQMax() doubles, so these are shifted by one less than the scalar version's. The result's the
		// same
		const ArgonHalf<int32_t> one{65536 << 13};
		for (StereoSample* const runEnd = out + numSamples; out != runEnd; out++) {
			phase += spinRate;
			pos += phase >> 24;
			phase &= kMaxSampleValue - 1;

			ArgonHalf<int32_t> strength2{(int32_t)((phase >> 8) << 13)};
			Argon<int32_t> strengths{one - strength2, strength2};
			auto products = Argon<int32_t>::Load(&pos->l).MultiplyFixedQMax(strengths);
			(products.GetLow() + products.GetHigh()).ShiftLeft<2>().StoreTo(&out->l);
		}

		// Reading only ever looks forwards, so what we've moved past can be cleared in one go
		std::fill(current_, pos, StereoSample{0, 0});
		current_ = pos;
		longPos = phase;
		lastShortPos = 0;
	}
	return wrapped;
}

namespace {

// Each input sample is spread over the buffer in a triangle centred on the write position. In units where one buffer
// sample is 65536, a buffer sample at distance d gets:
//   spinning slow: max(0, height - d) / 4 * slope
//   spinning fast: max(0, height - d / 16 * slope)
// which is the same thing with the rounding in different places. The two are kept as writeResampled() has them, scaled
// so that the high half of a doubling multiply by the weight needs no shift after it.
struct Triangle {
	int32_t height;
	int32_t slope;
};

template <bool fast>
[[gnu::always_inline]] inline ArgonHalf<int32_t> triangleWeights(ArgonHalf<int32_t> tapPositions,
                                                                 ArgonHalf<int32_t> fraction, ArgonHalf<int32_t> height,
                                                                 ArgonHalf<int32_t> slope) {
	ArgonHalf<int32_t> distance = tapPositions.SubtractAbs(fraction);
	ArgonHalf<int32_t> zero{0};
	if constexpr (fast) {
		return height.MultiplySubtract(distance.ShiftRight<4>(), slope).Max(zero);
	}
	else {
		return (height - distance).Max(zero).ShiftRight<2>() * slope;
	}
}

/// Add input, spread over numPairs pairs of buffer samples, the first at tapPositions[0] relative to writePos.
/// numPairs is an integral_constant where it's worth unrolling. Returns the new phase
template <bool fast>
[[gnu::always_inline]] inline uint32_t writeTriangles(std::span<const StereoSample> input, StereoSample* writePos,
                                                      uint32_t phase, uint32_t spinRate, Triangle triangle,
                                                      const ArgonHalf<int32_t>* tapPositions, auto numPairs) {
	const ArgonHalf<int32_t> height{triangle.height};
	const ArgonHalf<int32_t> slope{triangle.slope};

	auto writePair = [&](int32_t* tap, ArgonHalf<int32_t> positions, ArgonHalf<int32_t> fraction,
	                     Argon<int32_t> sample) {
		ArgonHalf<int32_t> weights = triangleWeights<fast>(positions, fraction, height, slope);
		Argon<int32_t> stereoWeights{ArgonHalf<int32_t>{weights[0]}, ArgonHalf<int32_t>{weights[1]}};
		Argon<int32_t>::Load(tap).MultiplyAddFixedQMax(sample, stereoWeights).StoreTo(tap);
	};

	for (const StereoSample& in : input) {
		phase += spinRate;
		writePos += phase >> 24;
		phase &= kMaxSampleValue - 1;

		ArgonHalf<int32_t> fraction{(int32_t)(phase >> 8)};
		ArgonHalf<int32_t> frame = ArgonHalf<int32_t>::Load(&in.l);
		Argon<int32_t> sample{frame, frame};

		if constexpr (requires { decltype(numPairs)::value; }) {
			[&]<size_t... pair>(std::index_sequence<pair...>) {
				(writePair(&writePos[2 * pair].l, tapPositions[pair], fraction, sample), ...);
			}(std::make_index_sequence<decltype(numPairs)::value>{});
		}
		else {
			for (int32_t pair = 0; pair < numPairs; pair++) {
				writePair(&writePos[2 * pair].l, tapPositions[pair], fraction, sample);
			}
		}
	}
	return phase;
}

} // namespace

DelayBuffer::BlockWriteResult DelayBuffer::writeResampledBlock(std::span<const StereoSample> input, bool clearing) {
	BlockWriteResult result{0, false};
	const uint32_t spinRate = resample_config_->actualSpinRate;
	const bool fast = spinRate >= kMaxSampleValue;
	// From here up the width of the triangle is limited but its slope isn't, so it's no longer a triangle
	constexpr uint32_t kMaxSpinRate = kMaxSampleValue * 8;
	const bool canUseBlocks = spinRate < kMaxSpinRate;

	Triangle triangle{};
	int32_t tapsLeft = 1;
	int32_t tapsRight = 2;
	constexpr size_t kMaxPairs = 16;
	std::array<ArgonHalf<int32_t>, kMaxPairs> tapPositions;
	int32_t numPairs = 0;

	if (canUseBlocks) {
		if (fast) {
			uint32_t halfWidth = resample_config_->spinRateForSpedUpWriting >> 8;
			tapsLeft = halfWidth >> 16;
			tapsRight = (halfWidth + 65535) >> 16;
			triangle = {(0xFFFFFFFF >> 4) << 2, (int32_t)(resample_config_->divideByRate << 2)};
		}
		else {
			triangle = {(int32_t)resample_config_->rateMultiple, (int32_t)(resample_config_->writeSizeAdjustment << 1)};
		}
		numPairs = (tapsLeft + 1 + tapsRight + 1) >> 1;
		tapsRight = numPairs * 2 - 1 - tapsLeft; // There may be one more, of no weight, to make up the last pair
		for (int32_t pair = 0; pair < numPairs; pair++) {
			int32_t position = (pair * 2 - tapsLeft) * 65536;
			tapPositions[pair] = ArgonHalf<int32_t>{position, position + 65536};
		}
	}

	while (!input.empty()) {
		size_t numSamples = 0;
		StereoSample* writePos = current_ - delaySpaceBetweenReadAndWrite;
		if (canUseBlocks) {
			// The whole run has to stay clear of the ends of the buffer, both where we're writing and where we're
			// clearing
			ptrdiff_t maxMove = end_ - 1 - current_;
			if (writePos < start_) {
				writePos += sizeIncludingExtra;
				maxMove = std::min(maxMove, end_ - 1 - tapsRight - writePos);
			}
			if (writePos - tapsLeft >= start_) {
				numSamples = samplesWithinMove(input.size(), maxMove);
			}
		}

		// Near the ends: one careful sample
		if (numSamples == 0) {
			int32_t strength2 = advance([&] {
				result.wrapped = (clearing ? clearAndMoveOn() : moveOn()) || result.wrapped;
				result.samplesMovedOn++;
			});
			writeResampled(input.front(), 65536 - strength2, strength2);
			input = input.subspan(1);
			continue;
		}

		uint32_t phase = longPos & (kMaxSampleValue - 1);
		int32_t moved = (phase + (uint64_t)spinRate * numSamples) >> 24;
		// The writes trail far enough behind that they never reach what's being cleared
		if (clearing) {
			std::fill(current_, current_ + moved, StereoSample{0, 0});
		}

		auto write = [&](auto isFast, auto pairs) {
			longPos = writeTriangles<decltype(isFast)::value>(input.first(numSamples), writePos - tapsLeft, phase,
			                                                  spinRate, triangle, tapPositions.data(), pairs);
		};
		if (!fast) {
			write(std::false_type{}, std::integral_constant<int32_t, 2>{});
		}
		else if (numPairs == 3) { // Up to 1.5x
			write(std::true_type{}, std::integral_constant<int32_t, 3>{});
		}
		else if (numPairs == 4) { // Up to 2x, beyond which the delay moves to a smaller buffer
			write(std::true_type{}, std::integral_constant<int32_t, 4>{});
		}
		else {
			write(std::true_type{}, numPairs);
		}

		lastShortPos = 0;
		current_ += moved;
		result.samplesMovedOn += moved;
		input = input.subspan(numSamples);
	}
	return result;
}
