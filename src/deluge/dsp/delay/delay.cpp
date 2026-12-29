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

#include "dsp/delay/delay.h"
#include "definitions_cxx.hpp"
#include "dsp/delay/delay_buffer.h"
#include "dsp/stereo_sample.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "model/sync.h"
#include "processing/engines/audio_engine.h"
#include <cstdlib>
#include <ranges>

extern int32_t spareRenderingBuffer[][SSI_TX_BUFFER_NUM_SAMPLES];

void Delay::informWhetherActive(bool newActive, int32_t userDelayRate) {

	bool previouslyActive = isActive();

	if (previouslyActive != newActive) {
		if (!newActive) {
			discardBuffers();
			return;
		}

setupSecondaryBuffer:
		Error result = secondaryBuffer.init(userDelayRate);
		if (result != Error::NONE) {
			return;
		}
		prepareToBeginWriting();
		postLPFL = 0;
		postLPFR = 0;
		return;
	}

	// Or if no change...

	// If it already was active...
	if (previouslyActive) {
		// If no writing has happened yet to this Delay, check that the buffer is the right size.
		// The delay time might have changed since it was set up, and we could be better off making a new buffer,
		// which is easily done now, before anything's been written
		if (!primaryBuffer.isActive() && secondaryBuffer.isActive()
		    && sizeLeftUntilBufferSwap == getAmountToWriteBeforeReadingBegins()) {

			auto [idealBufferSize, clamped] = DelayBuffer::getIdealBufferSizeFromRate(userDelayRate);

			if (idealBufferSize != secondaryBuffer.size()) {

				D_PRINTLN("new secondary buffer before writing starts");

				// Ditch that secondary buffer, make a new one
				secondaryBuffer.discard();
				goto setupSecondaryBuffer;
			}
		}
	}
}

void Delay::copySecondaryToPrimary() {
	primaryBuffer.discard();
	primaryBuffer = secondaryBuffer; // Does actual copying
	secondaryBuffer.invalidate();    // Make sure this doesn't try to get "deallocated" later
}

void Delay::copyPrimaryToSecondary() {
	secondaryBuffer.discard();
	secondaryBuffer = primaryBuffer; // Does actual copying
	primaryBuffer.invalidate();      // Make sure this doesn't try to get "deallocated" later
}

void Delay::prepareToBeginWriting() {
	sizeLeftUntilBufferSwap = getAmountToWriteBeforeReadingBegins(); // If you change this, make sure you
}

// Set the rate and feedback in the workingState before calling this
void Delay::setupWorkingState(Delay::State& workingState, uint32_t timePerInternalTickInverse, bool anySoundComingIn) {

	// Set some stuff up that we need before we make some decisions
	bool mightDoDelay = (isOnAtFeedback(workingState.delayFeedbackAmount) && (anySoundComingIn || repeatsUntilAbandon));

	if (mightDoDelay) {

		if (syncLevel != 0) {

			workingState.userDelayRate =
			    multiply_32x32_rshift32_rounded(workingState.userDelayRate, timePerInternalTickInverse);

			int64_t adjustedRate = workingState.userDelayRate;
			if (syncType == SYNC_TYPE_EVEN) {} // Do nothing
			else if (syncType == SYNC_TYPE_TRIPLET) {
				adjustedRate = adjustedRate * 3 / 2;
			}
			else if (syncType == SYNC_TYPE_DOTTED) {
				adjustedRate = adjustedRate * 2 / 3;
			}
			// Clamp after the sync-type adjustment so the final shift cannot overflow.
			int32_t limit = 2147483647 >> (syncLevel + 5);
			workingState.userDelayRate = static_cast<int32_t>(std::min<int64_t>(adjustedRate, limit));
			workingState.userDelayRate <<= (syncLevel + 5);
		}
	}

	// Tell it to allocate memory if that hasn't already happened
	informWhetherActive(mightDoDelay, workingState.userDelayRate);
	workingState.doDelay = isActive(); // Check that ram actually is allocated

	if (workingState.doDelay) {
		// If feedback has changed, or sound is coming in, reassess how long to leave the delay sounding for
		if (anySoundComingIn || workingState.delayFeedbackAmount != prevFeedback) {
			setTimeToAbandon(workingState);
			prevFeedback = workingState.delayFeedbackAmount;
		}
	}
}

void Delay::setTimeToAbandon(const Delay::State& workingState) {

	if (!workingState.doDelay) {
		repeatsUntilAbandon = 0;
	}
	else if (workingState.delayFeedbackAmount < 33554432) {
		repeatsUntilAbandon = 1;
	}
	else if (workingState.delayFeedbackAmount <= 100663296) {
		repeatsUntilAbandon = 2;
	}
	else if (workingState.delayFeedbackAmount <= 218103808) {
		repeatsUntilAbandon = 3;
	}
	else if (workingState.delayFeedbackAmount < 318767104) {
		repeatsUntilAbandon = 4;
	}
	else if (workingState.delayFeedbackAmount < 352321536) {
		repeatsUntilAbandon = 5;
	}
	else if (workingState.delayFeedbackAmount < 452984832) {
		repeatsUntilAbandon = 6;
	}
	else if (workingState.delayFeedbackAmount < 520093696) {
		repeatsUntilAbandon = 9;
	}
	else if (workingState.delayFeedbackAmount < 637534208) {
		repeatsUntilAbandon = 12;
	}
	else if (workingState.delayFeedbackAmount < 704643072) {
		repeatsUntilAbandon = 13;
	}
	else if (workingState.delayFeedbackAmount < 771751936) {
		repeatsUntilAbandon = 18;
	}
	else if (workingState.delayFeedbackAmount < 838860800) {
		repeatsUntilAbandon = 24;
	}
	else if (workingState.delayFeedbackAmount < 939524096) {
		repeatsUntilAbandon = 40;
	}
	else if (workingState.delayFeedbackAmount < 1040187392) {
		repeatsUntilAbandon = 110;
	}
	else {
		repeatsUntilAbandon = 255;
	}

	// if (!getRandom255()) D_PRINTLN(workingState.delayFeedbackAmount);
}

void Delay::hasWrapped() {
	if (repeatsUntilAbandon == 255) {
		return;
	}

	repeatsUntilAbandon--;
	if (!repeatsUntilAbandon) {
		// D_PRINTLN("discarding");
		discardBuffers();
	}
}

void Delay::discardBuffers() {
	primaryBuffer.discard();
	secondaryBuffer.discard();
	prevFeedback = 0;
	repeatsUntilAbandon = 0;
}

void Delay::initializeSecondaryBuffer(int32_t newNativeRate, bool makeNativeRatePreciseRelativeToOtherBuffer) {
	Error result = secondaryBuffer.init(newNativeRate, primaryBuffer.size());
	if (result != Error::NONE) {
		return;
	}
	D_PRINTLN("new buffer, size:  %d", secondaryBuffer.size());

	// 2 different options here for different scenarios. I can't very clearly remember how to describe the
	// difference
	if (makeNativeRatePreciseRelativeToOtherBuffer) {
		// D_PRINTLN("making precise");
		primaryBuffer.makeNativeRatePreciseRelativeToOtherBuffer(secondaryBuffer);
	}
	else {
		primaryBuffer.makeNativeRatePrecise();
		secondaryBuffer.makeNativeRatePrecise();
	}
	sizeLeftUntilBufferSwap = secondaryBuffer.size() + 5;
}

// The most samples a buffer can move on by for each sample rendered. DelayBuffer::advance() counts them in a uint8_t
constexpr uint32_t kMaxMovePerSample = 255;

// How far past the swap a window may go on reading from the primary buffer, in samples of whichever buffer has the
// lower native rate. Enough for the longest window at 8x
constexpr uint32_t kMaxMovePastSwap = 8 * SSI_TX_BUFFER_NUM_SAMPLES;

size_t Delay::samplesUntilBufferSwap(int32_t userDelayRate, size_t maxSamples) const {
	if (!primaryBuffer.isActive() || !secondaryBuffer.isActive() || userDelayRate <= 0) {
		return maxSamples;
	}
	uint64_t rate = limitRateWhileSwapping(userDelayRate);
	uint64_t distance = (uint64_t)std::max<int32_t>(sizeLeftUntilBufferSwap + 1, 0) * secondaryBuffer.nativeRate();
	uint64_t allowance =
	    (uint64_t)kMaxMovePastSwap * std::min(primaryBuffer.nativeRate(), secondaryBuffer.nativeRate());
	if (maxSamples * rate <= distance + allowance) {
		return maxSamples;
	}
	// One too many at most, and never 0
	return std::min<uint64_t>(distance / rate + 1, maxSamples);
}

// While there are two buffers they have to keep in step, so neither can be allowed to reach the limit on its own
int32_t Delay::limitRateWhileSwapping(int32_t userDelayRate) const {
	if (!primaryBuffer.isActive() || !secondaryBuffer.isActive()) {
		return userDelayRate;
	}
	uint64_t limit = (uint64_t)std::min(primaryBuffer.nativeRate(), secondaryBuffer.nativeRate()) * kMaxMovePerSample;
	return std::min<uint64_t>(userDelayRate, limit);
}

// Both buffers go round once per delay time, and limitRateWhileSwapping() keeps that so whatever the rate does in the
// meantime. So once the secondary buffer is far enough along, anything written to the primary would only be reached
// after the secondary has taken over. This relies on process() not reading on far from the primary past the swap
bool Delay::secondaryWillReplacePrimaryBeforeRead() const {
	if (!secondaryBuffer.isActive()) {
		return false;
	}
	// A move of one sample takes a buffer time in proportion to its native rate. Allow for the width of a resampled
	// write at up to 8x and the rounding of the rates, and then for a few samples rendered at the fastest rate there
	// might be by then: that covers the wider writes beyond 8x, and stopping one sample after the swap was due.
	// Lastly, allow for the rest of the window it's due in
	constexpr uint64_t kMargin = 32;
	constexpr uint64_t kMarginAtFastestRate = 4 * kMaxMovePerSample;
	uint64_t primaryRate = primaryBuffer.nativeRate();
	uint64_t secondaryRate = secondaryBuffer.nativeRate();
	uint64_t margin = kMargin * (primaryRate + secondaryRate)
	                  + (kMarginAtFastestRate + kMaxMovePastSwap) * std::min(primaryRate, secondaryRate);
	uint64_t timeUntilSwap = std::max<int32_t>(sizeLeftUntilBufferSwap, 0) * secondaryRate;
	uint64_t timeUntilRead = primaryBuffer.size() * primaryRate;
	return timeUntilSwap + margin < timeUntilRead;
}

void Delay::process(std::span<StereoSample> buffer, const State& delayWorkingState) {
	if (!delayWorkingState.doDelay) {
		return;
	}

	// The secondary buffer takes over at the end of the window it's ready in. But if the rate's so fast that the
	// primary, which may not have been written to for a while, would run out by then, stop where it's ready and carry
	// on from there
	while (!buffer.empty() && isActive()) { // The delay may be abandoned on the way
		size_t numSamples = samplesUntilBufferSwap(delayWorkingState.userDelayRate, buffer.size());
		processUpToBufferSwap(buffer.first(numSamples), delayWorkingState);
		buffer = buffer.subspan(numSamples);
	}
}

void Delay::processUpToBufferSwap(std::span<StereoSample> buffer, const State& delayWorkingState) {
	if (delayWorkingState.userDelayRate != userRateLastTime) {
		userRateLastTime = delayWorkingState.userDelayRate;
		countCyclesWithoutChange = 0;
	}
	else {
		countCyclesWithoutChange += buffer.size();
	}

	// If just a single buffer is being used for reading and writing, we can consider making a 2nd buffer
	if (!secondaryBuffer.isActive()) {

		// If resampling previously recorded as happening, or just about to be recorded as happening
		if (primaryBuffer.resampling() || delayWorkingState.userDelayRate != primaryBuffer.nativeRate()) {

			// If delay speed has settled for a split second...
			if (countCyclesWithoutChange >= (kSampleRate >> 3)) {
				// D_PRINTLN("settling");
				initializeSecondaryBuffer(delayWorkingState.userDelayRate, true);
			}

			// If spinning at double native rate, there's no real need to be using such a big buffer, so make a new
			// (smaller) buffer at our new rate
			else if (delayWorkingState.userDelayRate >= (primaryBuffer.nativeRate() << 1)) {
				initializeSecondaryBuffer(delayWorkingState.userDelayRate, false);
			}

			// If spinning below native rate, the quality's going to be suffering, so make a new buffer whose native
			// rate is half our current rate (double the quality)
			else if (delayWorkingState.userDelayRate < primaryBuffer.nativeRate() >> 1) {
				initializeSecondaryBuffer(delayWorkingState.userDelayRate >> 1, false);
			}
		}
	}

	int32_t rate = limitRateWhileSwapping(delayWorkingState.userDelayRate);

	// Figure some stuff out for the primary buffer
	primaryBuffer.setupForRender(rate);

	// Figure some stuff out for the secondary buffer - only if it's active
	if (secondaryBuffer.isActive()) {
		secondaryBuffer.setupForRender(rate);
	}

	bool wrapped = false;

	std::span<StereoSample> working_buffer{reinterpret_cast<StereoSample*>(spareRenderingBuffer[0]), buffer.size()};

	GeneralMemoryAllocator::get().checkStack("delay");

	StereoSample* primaryBufferOldPos;
	uint32_t primaryBufferOldLongPos;
	uint8_t primaryBufferOldLastShortPos;

	// If nothing to read yet, easy
	if (!primaryBuffer.isActive()) {
		std::fill(working_buffer.begin(), working_buffer.end(), StereoSample{0, 0});
	}

	// Or...
	else {

		primaryBufferOldPos = &primaryBuffer.current();
		primaryBufferOldLongPos = primaryBuffer.longPos;
		primaryBufferOldLastShortPos = primaryBuffer.lastShortPos;

		// Native read
		if (primaryBuffer.isNative()) {
			wrapped = primaryBuffer.clearAndReadNative(working_buffer);
		}

		// Or, resampling read
		else {

			wrapped = primaryBuffer.clearAndReadResampled(working_buffer);
		}
	}

	// Native writes to the primary buffer can go straight in as each sample's feedback is worked out below. Otherwise
	// the feedback goes back into the working buffer, to be written afterwards
	bool writePrimaryNow = primaryBuffer.isActive() && primaryBuffer.isNative() && !secondaryBuffer.isActive();
	StereoSample* feedbackPos = working_buffer.data();
	StereoSample* feedbackStart = working_buffer.data();
	StereoSample* feedbackEnd = working_buffer.data() + working_buffer.size();
	if (writePrimaryNow) {
		feedbackPos = primaryBufferOldPos - delaySpaceBetweenReadAndWrite;
		if (feedbackPos < primaryBuffer.begin()) {
			feedbackPos += primaryBuffer.sizeIncludingExtra;
		}
		feedbackStart = primaryBuffer.begin();
		feedbackEnd = primaryBuffer.end();
	}

	// Go through what we grabbed, saturating and filtering it, sending it to the audio output buffer, and also
	// preparing it to be fed back into the delay. All in one pass, with the filter state kept in registers
	auto feedBack = [&](auto saturate, auto pingPongStereo) {
		int32_t lpfL = postLPFL;
		int32_t lpfR = postLPFR;
		StereoSample* input = working_buffer.data();
		StereoSample* output = buffer.data();
		StereoSample* const inputEnd = input + working_buffer.size();
		// Rather than check for the feedback wrapping around for every sample, go in runs up to where it wraps
		while (input != inputEnd) {
			StereoSample* const runEnd = input + std::min(inputEnd - input, feedbackEnd - feedbackPos);
			for (; input != runEnd; input++, output++) {
				StereoSample current{saturate(input->l), saturate(input->r)};

				// HPF on delay output, to stop it "farting out". Corner frequency is somewhere around 40Hz after many
				// repetitions
				int32_t distanceToGoL = current.l - lpfL;
				lpfL += distanceToGoL >> 11;
				current.l -= lpfL;

				int32_t distanceToGoR = current.r - lpfR;
				lpfR += distanceToGoR >> 11;
				current.r -= lpfR;

				// Feedback calculation, and combination with input
				StereoSample in = *output;
				StereoSample feedback;
				if constexpr (pingPongStereo) {
					feedback.l = current.r;
					feedback.r = ((in.l + in.r) >> 1) + current.l;
				}
				else {
					feedback = current + in;
				}

				// Output
				*output = in + current;
				*feedbackPos++ = feedback;
			}
			if (feedbackPos == feedbackEnd) {
				feedbackPos = feedbackStart;
			}
		}
		postLPFL = lpfL;
		postLPFR = lpfR;
	};
	auto feedBackWith = [&](auto saturate) {
		if (pingPong && AudioEngine::renderInStereo) {
			feedBack(saturate, std::true_type{});
		}
		else {
			feedBack(saturate, std::false_type{});
		}
	};

	int32_t feedbackAmount = delayWorkingState.delayFeedbackAmount;
	if (analog) {

		ir_processor.process(working_buffer);

		// Reduce headroom, since this sounds ok with analog sim. The saturation amount is fixed for the whole
		// buffer, so pick the tanh once rather than switching on it for every sample
		switch (delayWorkingState.analog_saturation) {
		case 8:
			feedBackWith([feedbackAmount](int32_t input) {
				return getTanH<8>(multiply_32x32_rshift32(input, feedbackAmount)) << 2;
			});
			break;
		case 5:
			feedBackWith([feedbackAmount](int32_t input) {
				return getTanH<5>(multiply_32x32_rshift32(input, feedbackAmount)) << 2;
			});
			break;
		default:
			feedBackWith([feedbackAmount, saturation = delayWorkingState.analog_saturation](int32_t input) {
				return getTanHUnknown(multiply_32x32_rshift32(input, feedbackAmount), saturation) << 2;
			});
			break;
		}
	}

	else {
		// Leave more headroom, because making it clip sounds bad with pure digital
		feedBackWith([feedbackAmount](int32_t input) {
			return signed_saturate<32 - 3>(multiply_32x32_rshift32(input, feedbackAmount)) << 2;
		});
	}

	// And actually feedback being applied back into the actual delay primary buffer, if that wasn't done above...
	if (primaryBuffer.isActive() && !writePrimaryNow && !secondaryWillReplacePrimaryBeforeRead()) {

		// Native
		if (primaryBuffer.isNative()) {
			StereoSample* writePos = primaryBufferOldPos - delaySpaceBetweenReadAndWrite;
			if (writePos < primaryBuffer.begin()) {
				writePos += primaryBuffer.sizeIncludingExtra;
			}

			for (StereoSample sample : working_buffer) {
				primaryBuffer.writeNativeAndMoveOn(sample, &writePos);
			}
		}

		// Resampling
		else {
			primaryBuffer.setCurrent(primaryBufferOldPos);
			primaryBuffer.longPos = primaryBufferOldLongPos;
			primaryBuffer.lastShortPos = primaryBufferOldLastShortPos;

			primaryBuffer.writeResampledBlock(working_buffer, false);
		}
	}

	// And secondary buffer
	// If secondary buffer active, we need to tick it along and write to it too
	if (secondaryBuffer.isActive()) {

		// We want to disregard whatever the primary buffer told us, and just use the secondary one now
		wrapped = false;

		// Native
		if (secondaryBuffer.isNative()) {
			for (StereoSample sample : working_buffer) {
				wrapped = secondaryBuffer.clearAndMoveOn() || wrapped;
				sizeLeftUntilBufferSwap--;

				// Write to secondary buffer
				secondaryBuffer.writeNative(sample);
			};
		}

		// Resampled
		else {
			auto written = secondaryBuffer.writeResampledBlock(working_buffer, true);
			wrapped = written.wrapped;
			sizeLeftUntilBufferSwap -= written.samplesMovedOn;
		}

		if (sizeLeftUntilBufferSwap < 0) {
			copySecondaryToPrimary();
		}
	}

	if (wrapped) {
		hasWrapped();
	}
}
