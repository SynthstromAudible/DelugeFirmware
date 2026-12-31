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
#include "dsp/filter/lpladder.h"
#include "dsp/filter/four_step.h"
#include "dsp/filter/four_step_saturated.h"
#include "dsp/filter/ladder_components.h"
#include "processing/engines/audio_engine.h"
#include <argon.hpp>

namespace deluge::dsp::filter {
const int16_t resonanceThresholdsForOversampling[] = {
    16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384,
    16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384,
    16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384,
    16384, // 48
    16384, // 49
    16384, // 50
    16384,
    15500, // 52
    20735, // 14848,
    17000, // 12800, // 54
    9000,  // 4300,
    9000,  // 56
    9000,  9000,  9000,  9000,  9000,  9000,  9000,  9000,
};

const int16_t resonanceLimitTable[] = {
    32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
    32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
    32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767, 32767,
    32767, // 48
    32767, // 49
    32767, // 50
    32767,
    28415, // 30000, // 52
    20000, // 23900,
    17000, // 19000, // 54
    17000, // 19000,
    17000, // 19000, // 56
    17000, 17000, 17000, 17000, 17000, 17000, 17000, 17000,
};

q31_t LpLadderFilter::setConfig(q31_t lpfFrequency, q31_t lpfResonance, FilterMode lpfmode, q31_t lpfMorph,
                                q31_t filterGain) {
	lpfMode = lpfmode;
	morph = lpfMorph;
	// Hot transistor ladder - needs oversampling and stuff
	if (lpfMode == FilterMode::TRANSISTOR_24DB_DRIVE) {

		int32_t resonance = ONE_Q31 - (lpfResonance << 2); // Limits it
		processedResonance = ONE_Q31 - resonance;          // Always between 0 and 2. 1 represented as 1073741824

		int32_t logFreq = quickLog(lpfFrequency);

		doOversampling = false; // StorageManager::devVarA;

		logFreq = std::min(logFreq, (int32_t)63 << 24);

		if (AudioEngine::cpuDireness < 14 && (logFreq >> 24) > 51) {
			int32_t resonanceThreshold = interpolateTableSigned(logFreq, 30, resonanceThresholdsForOversampling, 6);
			doOversampling = (processedResonance > resonanceThreshold);
		}

		if (doOversampling) {

			lpfFrequency >>= 1;

			logFreq -= 33554432;

			// Adjustment for how the oversampling shifts the frequency just slightly
			lpfFrequency -= (multiply_32x32_rshift32_rounded(logFreq, lpfFrequency) >> 8) * 34;
			// + (lpfFrequency >> 8) * StorageManager::devVarB;

			// Enforce a max frequency. Otherwise we'll generate stuff which will cause problems for down-sampling
			// again. But only if resonance is high. If it's low, we need to be able to get the freq high, to let all
			// the HF through that we want to hear
			lpfFrequency = std::min((int32_t)39056384, lpfFrequency);

			int32_t resonanceLimit = interpolateTableSigned(logFreq, 30, resonanceLimitTable, 6);

			processedResonance = std::min(processedResonance, resonanceLimit);
		}
	}

	// Cold transistor ladder
	if ((lpfMode == FilterMode::TRANSISTOR_24DB) || (lpfMode == FilterMode::TRANSISTOR_12DB)) {
		// Some long-winded stuff to make it so if frequency goes really low, resonance goes down. This is tuned a bit,
		// but isn't perfect

		int32_t howMuchToKeep = ONE_Q31 - 1 * 33;

		int32_t resonanceUpperLimit = 510000000; // Prone to feeding back lots

		int32_t resonance = ONE_Q31 - (std::min(lpfResonance, resonanceUpperLimit) << 2); // Limits it
		resonance = multiply_32x32_rshift32_rounded(resonance, resonance) << 1;

		// ONE_Q31 - rawResonance2;
		// Always between 0 and 2. 1 represented as 1073741824
		processedResonance = ONE_Q31 - resonance;
		processedResonance = multiply_32x32_rshift32_rounded(processedResonance, howMuchToKeep) << 1;
	}

	curveFrequency(lpfFrequency);
	// for backwards compatibility, equivalent to prior lower limit on tan
	moveability = std::max(fc, (q31_t)4317840);
	// min moveability is 4317840
	//  Half ladder
	if (lpfMode == FilterMode::TRANSISTOR_12DB) {
		// Between -2 and 0. 1 represented as 1073741824
		int32_t moveabilityNegative = moveability - 1073741824;
		lpf2Feedback = multiply_32x32_rshift32_rounded(moveabilityNegative, divideBy1PlusTannedFrequency) << 1;
		lpf1Feedback = multiply_32x32_rshift32_rounded(lpf2Feedback, moveability) << 1;
		// 1 represented as 67108864
		int32_t onePlusThing = 67108864
		                       + multiply_32x32_rshift32_rounded(
		                           processedResonance,
		                           multiply_32x32_rshift32_rounded(
		                               moveabilityNegative, multiply_32x32_rshift32_rounded(moveability, moveability)));
		divideByTotalMoveabilityAndProcessedResonance = (q31_t)(0x1p56 / (double)onePlusThing);
	}

	// Full ladder
	else {
		lpf3Feedback = multiply_32x32_rshift32_rounded(divideBy1PlusTannedFrequency, moveability);
		lpf2Feedback = multiply_32x32_rshift32_rounded(lpf3Feedback, moveability) << 1;
		lpf1Feedback = multiply_32x32_rshift32_rounded(lpf2Feedback, moveability) << 1;

		// 1 represented as 67108864
		int32_t onePlusThing =
		    67108864
		    + (multiply_32x32_rshift32_rounded(
		        moveability,
		        multiply_32x32_rshift32_rounded(
		            moveability, multiply_32x32_rshift32_rounded(
		                             moveability, multiply_32x32_rshift32_rounded(moveability, processedResonance)))));
		divideByTotalMoveabilityAndProcessedResonance = (q31_t)(0x1p56 / (double)onePlusThing);
	}

	if (lpfMode != FilterMode::TRANSISTOR_24DB_DRIVE) { // Cold transistor ladder only
		// Extra feedback - but only if freq isn't too high. Otherwise we get aliasing
		if (tannedFrequency <= 304587486) {
			processedResonance = multiply_32x32_rshift32_rounded(processedResonance, 1150000000) << 1;
		}
		else {
			processedResonance >>= 1;
		}

		int32_t a = std::min(lpfResonance, (int32_t)536870911);
		a = 536870912 - a;
		a = multiply_32x32_rshift32(a, a) << 3;
		a = 536870912 - a;
		int32_t gainModifier = 268435456 + a;
		filterGain = multiply_32x32_rshift32(filterGain, gainModifier) << 3;
	}

	// Drive filter - increase output amplitude
	else {
		// overallOscAmplitude <<= 2;
		filterGain *= 0.8;
	}
	return filterGain;
}

// How doFilter() and doFilterStereo() run the ladders
//
// Straight down, a sample of the ladder is one long chain: the feedback waits for the last stage, the input for the
// feedback, the tanh for the input, and each stage for the one before it. Most of the time went on waiting, not on
// arithmetic. There are four ways round that here, picked once per buffer:
//  - With no resonance or saturation (the cold ladders) nothing's fed back, so renderPlain() takes a sample through the
//    last stages next to the following one through the first.
//  - With no saturation (morph 0, resonance up to about 6 of 50, the cold ladders) the ladder is linear, so FourStep
//    works out four samples at once.
//  - With it, renderSaturated() and renderDrive() look ahead. What the stages will feed back next sample is a weighted
//    sum of their states now and of the sample going in (see Lookahead), so it's worked out next to the stages instead
//    of after them. It's the same ladder, to rounding.
//  - In stereo with it, FourStepSaturated does four samples at once on NEON, bar the saturation itself. It takes both
//    sides to keep NEON busy.
// They need the cutoff to hold still for a while. Its noise is lowpassed at 55Hz, so that's stepped once per render, by
// as much as it would have moved in it (nextMoveability()), rather than every sample.
[[gnu::hot]] void LpLadderFilter::doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	if (sampleIncrement == 1) {
		render<false>(startSample, endSample - startSample);
	}
	else {
		for (; startSample < endSample; startSample += sampleIncrement) {
			render<false>(startSample, 1);
		}
	}
}

[[gnu::hot]] void LpLadderFilter::doFilterStereo(q31_t* startSample, q31_t* endSample) {
	render<true>(startSample, (endSample - startSample) >> 1);
}

float LpLadderFilter::passbandGain() const {
	// The ladder with every stage settled at the same x: x = (input - resonance * feedback * x) * divide
	constexpr float kOne = 1 << 30;
	const float divide = static_cast<float>(divideByTotalMoveabilityAndProcessedResonance) / kOne;
	const float feedback = (static_cast<float>(lpf1Feedback) + static_cast<float>(lpf2Feedback)
	                        + (lpfMode == FilterMode::TRANSISTOR_24DB ? static_cast<float>(lpf3Feedback) : 0.f)
	                        + static_cast<float>(divideBy1PlusTannedFrequency))
	                       / kOne;
	const float resonance = static_cast<float>(processedResonance) / (1 << 29);
	return 2 * divide / (1 + divide * resonance * feedback);
}

/// Half a passbandGain(), as that's what fits
static q31_t halfGain(float gain) {
	return gain >= 2 ? ONE_Q31 : static_cast<q31_t>(gain * (1 << 30));
}

void LpLadderFilter::leaveOpen(const q31_t* endSample, bool stereo, float gain) {
	const q31_t half = halfGain(gain);
	l.settle(multiply_32x32_rshift32(endSample[stereo ? -2 : -1], half) << 1);
	r.settle(multiply_32x32_rshift32(endSample[-1], half) << 1);
	dryFade = 0;
}

[[gnu::hot]] void LpLadderFilter::passOpen(q31_t* startSample, q31_t* endSample, bool stereo, float gain) {
	constexpr size_t kLanes = Argon<int32_t>::lanes;
	const q31_t half = halfGain(gain);
	const Argon<int32_t> halves{half};
	q31_t* sample = startSample;
	for (; sample + kLanes <= endSample; sample += kLanes) {
		Argon<int32_t>::Load(sample).MultiplyFixedQMax(halves).ShiftLeft<1>().StoreTo(sample);
	}
	for (; sample < endSample; sample++) {
		*sample = multiply_32x32_rshift32(*sample, half) << 2;
	}
	// The ladder doubles its last stage
	l.settle(endSample[stereo ? -2 : -1] >> 1);
	r.settle(endSample[-1] >> 1);
	dryFade = 0;
}

/// For the analog-ness, the cutoff gets some heavily lowpassed noise: 0.45% RMS, below about 55Hz
[[gnu::always_inline]] inline float LpLadderFilter::nextMoveability(size_t numSamples) {
	constexpr float kSamples = 128;    // The noise's time constant
	constexpr float kDepth = 3.64e-12; // From full scale noise to the share of the cutoff
	const float half = static_cast<float>(numSamples) * (0.5f / kSamples);
	const float scale = 1.f / (1.f + half);
	// Keeps the noise's RMS the same whatever the length of the step
	const float fresh = 2.f * std::sqrt(half) * scale * kDepth;
	wobble_ = wobble_ * (1.f - half) * scale + fresh * static_cast<float>(getNoise());
	return static_cast<float>(moveability) * 0x1p-31f * (1.f + wobble_);
}

/// What a ladder's stages feed back next sample, from what's known this sample: input * the sample going into the first
/// stage + the sum of states[i] * each stage's state before it.
///
/// A stage outputs b = s + m(x - s), and leaves its state at s + 2m(x - s). So the weights come from going back through
/// the stages, from the last one: what a stage's input is worth, given what its output and its new state are.
template <size_t kStages>
struct Lookahead {
	std::array<float, kStages> states;
	float input;

	[[gnu::always_inline]] Lookahead(const std::array<float, kStages>& feedback, float moveability) {
		float output = 0.f; // What the stage's output is worth. The last one's goes nowhere
		for (size_t i = kStages; i-- > 0;) {
			states[i] = feedback[i] * (1.f - 2.f * moveability) + output * (1.f - moveability);
			output = moveability * (2.f * feedback[i] + output);
		}
		input = output;
	}
};

// The two loops below are in the order they run in (FILTER_NO_REORDER). On the left, so to speak, is the way from what
// the stages will feed back to the next sample's way into them, and on the right this sample's way through them:
//
//   what the last stage and x feed back     x through the first stages
//   the next input, less that               what the first stages will feed back after next
//   its tanh                                x through the last stages
//
// Each stage's output is at half its input's scale (halvingStage()), so state i is kept 2^i down from the first, and
// its weights are 2^i up.

/// The cold ladders with saturation
template <size_t kStages, size_t kIncrement>
[[gnu::noinline, FILTER_NO_REORDER]] void LpLadderFilter::renderSaturated(q31_t* sample, size_t numSamples,
                                                                          LpLadderState& state, float m) const {
	constexpr auto multiply = multiply_32x32_rshift32_rounded;
	constexpr auto accumulate = multiply_accumulate_32x32_rshift32_rounded;
	// The sum that goes into the tanh is at its scale, or half that with four stages, as with the most resonance the
	// last one's weight wouldn't fit
	constexpr uint32_t kTanhShift = kStages == 4 ? 1 : 0;
	constexpr float kSum = 0x1p32f / 64 / (1 << kTanhShift);
	using Saturated = TanhFromLines<kTanhShift>;
	auto stateWeight = [](float weight, size_t i) { return toFixed(-weight, kSum * static_cast<float>(1 << i)); };

	const float gain = inputGain();
	const std::array<float, kStages> feedback = feedbacks<kStages>(gain * resonanceGain());
	const q31_t in = toFixed(gain + static_cast<float>(morph) * 0x1p-31f, kSum);
	const int32_t* const lines = tanhLines();

	q31_t fedBack = 0;
	for (size_t i = 0; i < 4; i++) {
		state.stages[i] = std::clamp<q31_t>(state.stages[i], -(1 << 29), 1 << 29) >> i;
		if (i < kStages) {
			fedBack += multiply(state.stages[i], stateWeight(feedback[i], i));
		}
	}
	auto [s0, s1, s2, s3] = state.stages; // Not in an array, so they stay in registers

	q31_t x = Saturated{lines, accumulate(fedBack, *sample, in)} >> 3;
	const Lookahead<kStages> lookahead{feedback, m};
	const q31_t moves = toFixed(m, 0x1p31f);
	const q31_t next = toFixed(-lookahead.input, kSum / 2);
	const q31_t next0 = stateWeight(lookahead.states[0], 0);
	const q31_t next1 = stateWeight(lookahead.states[1], 1);
	const q31_t next2 = stateWeight(lookahead.states[2], 2);
	const q31_t next3 = kStages == 4 ? stateWeight(lookahead.states[kStages - 1], 3) : 0;

	q31_t fromStates = multiply(s0, next0);
	fromStates = accumulate(fromStates, s1, next1);
	if constexpr (kStages == 4) {
		fromStates = accumulate(fromStates, s2, next2);
	}
	// The last sample of all has none after it to work out the way in of
	const q31_t* const end = sample + (numSamples - 1) * kIncrement;
	while (sample != end) {
		fedBack = kStages == 4 ? accumulate(fromStates, s3, next3) : accumulate(fromStates, s2, next2);
		const q31_t one = halvingStage(s0, x, moves);
		fedBack = accumulate(fedBack, x, next);
		const q31_t input = sample[kIncrement];
		const q31_t two = halvingStage(s1, one, moves);
		s0 = halvingStageNext(s0, one);
		const q31_t sum = accumulate(fedBack, input, in);
		fromStates = multiply(s0, next0);
		const q31_t three = halvingStage(s2, two, moves);
		s1 = halvingStageNext(s1, two);
		const Saturated saturated{lines, sum};
		fromStates = accumulate(fromStates, s1, next1);
		s2 = halvingStageNext(s2, three);
		q31_t out;
		if constexpr (kStages == 4) {
			const q31_t four = halvingStage(s3, three, moves);
			x = saturated >> 3;
			fromStates = accumulate(fromStates, s2, next2);
			s3 = halvingStageNext(s3, four);
			out = four << 4;
		}
		else {
			// The 12dB ladder's last stage is an allpass
			out = ((three << 2) - two) << 2;
			x = saturated >> 3;
		}
		*sample = out;
		sample += kIncrement;
	}
	const q31_t one = halvingStage(s0, x, moves);
	const q31_t two = halvingStage(s1, one, moves);
	const q31_t three = halvingStage(s2, two, moves);
	q31_t out = ((three << 2) - two) << 2;
	if constexpr (kStages == 4) {
		const q31_t four = halvingStage(s3, three, moves);
		s3 = halvingStageNext(s3, four);
		out = four << 4;
	}
	*sample = out;
	state.stages = {halvingStageNext(s0, one), halvingStageNext(s1, two) << 1, halvingStageNext(s2, three) << 2,
	                s3 << 3};
}

/// The drive ladder, with a tanh on what it feeds back and another on the way out
template <bool kSaturate, bool kOversample, size_t kIncrement>
[[gnu::noinline, FILTER_NO_REORDER]] void LpLadderFilter::renderDrive(q31_t* sample, size_t numSamples,
                                                                      LpLadderState& state, float m) const {
	constexpr auto multiply = multiply_32x32_rshift32_rounded;
	constexpr auto accumulate = multiply_accumulate_32x32_rshift32_rounded;
	// What's fed back is added up at a 32nd of its tanh's scale, as the last stage's weight is the largest. That's
	// still finer than it needs, with how hard it drives the tanh. The way in is added up at its tanh's scale, or with
	// no tanh there at a quarter of the stages'
	constexpr float kSumFromState = 0x1p32f / 64;
	constexpr float kIn = kSaturate ? 0x1p26f : 0x1p30f;
	auto stateWeight = [](float weight, size_t i) {
		return toFixed(weight, kSumFromState * static_cast<float>(1 << (i + 1)));
	};

	const float gain = inputGain();
	const std::array<float, 4> feedback = feedbacks<4>(1.f);
	const q31_t in = toFixed(gain + (kSaturate ? static_cast<float>(morph) * 0x1p-31f : 0.f), kIn);
	const q31_t resonance = toFixed(-gain * resonanceGain(), kIn / 16); // For a fed back tanh 16 times too loud
	const int32_t* const lines = tanhLines();

	q31_t fedBack = 0;
	for (size_t i = 0; i < 4; i++) {
		state.stages[i] >>= i + 1;
		// The last one's comes to 2 with the cutoff at 0, which is just past what fits
		fedBack += multiply(state.stages[i], stateWeight(std::min(feedback[i], 1.999999f), i));
	}
	auto [s0, s1, s2, s3] = state.stages;

	auto intoStages = [&](q31_t sum) [[gnu::always_inline]] {
		// Without a lot of resonance the input isn't saturated: that's where we'd get the most aliasing.
		// Less the 1 that the lines add, or with enough resonance to sound by itself it would start to from silence
		return kSaturate ? TanhFromLines<>{lines, sum - 1} >> 4 : sum << 2;
	};
	q31_t input = multiply(*sample, in);
	q31_t x = intoStages(accumulate(input, TanhFromLines<5>{lines, fedBack} >> 5, resonance));
	const Lookahead<4> lookahead{feedback, m};
	const q31_t moves = toFixed(m, 0x1p31f);
	const q31_t next = toFixed(lookahead.input, kSumFromState);
	const q31_t next0 = stateWeight(lookahead.states[0], 0);
	const q31_t next1 = stateWeight(lookahead.states[1], 1);
	const q31_t next2 = stateWeight(lookahead.states[2], 2);
	const q31_t next3 = stateWeight(lookahead.states[3], 3);

	q31_t fromStates = multiply(s0, next0);
	fromStates = accumulate(fromStates, s1, next1);
	fromStates = accumulate(fromStates, s2, next2);
	/// x through the stages, and the way in for the next one
	auto step = [&]<bool kLast>() __attribute__((always_inline)) {
		fedBack = accumulate(fromStates, s3, next3);
		const q31_t one = halvingStage(s0, x, moves);
		fedBack = accumulate(fedBack, x, next);
		if constexpr (kLast) {
			input = sample[kIncrement];
		}
		const q31_t two = halvingStage(s1, one, moves);
		s0 = halvingStageNext(s0, one);
		if constexpr (kLast) {
			input = multiply(input, in);
		}
		const TanhFromLines<5> saturatedBack{lines, fedBack};
		const q31_t three = halvingStage(s2, two, moves);
		s1 = halvingStageNext(s1, two);
		fromStates = multiply(s0, next0);
		const q31_t back = saturatedBack >> 5;
		const q31_t four = halvingStage(s3, three, moves);
		s2 = halvingStageNext(s2, three);
		const q31_t sum = accumulate(input, back, resonance);
		fromStates = accumulate(fromStates, s1, next1);
		s3 = halvingStageNext(s3, four);
		if constexpr (kLast) {
			const TanhFromLines<1> out{lines, four};
			x = intoStages(sum);
			fromStates = accumulate(fromStates, s2, next2);
			*sample = out >> 6;
			sample += kIncrement;
		}
		else {
			fromStates = accumulate(fromStates, s2, next2);
			x = intoStages(sum);
		}
	};
	const q31_t* const end = sample + (numSamples - 1) * kIncrement;
	while (sample != end) {
		// Insanely, just doubling up our input values to oversample works better than fancy interpolation. And the
		// downsampling is crude too: every second sample's kept, with no anti-aliasing filter, as the ladder takes
		// care of most of what's up there
		if constexpr (kOversample) {
			step.template operator()<false>();
		}
		step.template operator()<true>();
	}
	if constexpr (kOversample) {
		step.template operator()<false>();
	}
	// The last sample of all has none after it to work out the way in of
	const q31_t one = halvingStage(s0, x, moves);
	const q31_t two = halvingStage(s1, one, moves);
	const q31_t three = halvingStage(s2, two, moves);
	const q31_t four = halvingStage(s3, three, moves);
	*sample = TanhFromLines<1>{lines, four} >> 6;
	state.stages = {halvingStageNext(s0, one) << 1, halvingStageNext(s1, two) << 2, halvingStageNext(s2, three) << 3,
	                halvingStageNext(s3, four) << 4};
}

/// What a cold ladder does in one sample, without saturation
///
/// The first stage's input x is gain * the input - the sum of each stage's state times its feedback. With the feedback
/// left out of x, stage i's output gets m^i of x, m^(i - j) (1 - m) of the state of a stage j before it, and 1 - m of
/// its own state. And its state moves to twice its output less that state.
template <size_t kStages>
[[gnu::always_inline]] static inline typename FourStep<kStages>::OneStep
oneStep(float m, float gain, const std::array<float, kStages>& feedback) {
	using Vec = Argon<float>;
	const float m2 = m * m;
	const float m3 = m2 * m;
	const float keep = 1.f - m;
	constexpr bool kFull = kStages == 4;

	// Twice the outputs, from x and from a state. That starts at its own stage, so there are zeros ahead of it to load
	// the later stages' from
	const std::array<float, 4> fromX{2 * m, 2 * m2, 2 * m3, kFull ? 2 * m2 * m2 : 0.f};
	const std::array<float, 7> fromState{
	    0.f, 0.f, 0.f, 1.f - 2 * m, 2 * m * keep, 2 * m2 * keep, kFull ? 2 * m3 * keep : 0.f};
	std::array<float, 4> fedBack{};
	std::copy(feedback.begin(), feedback.end(), fedBack.begin());

	const Vec x = Vec::Load(fromX.data());
	std::array<Vec, 4> states;
	for (size_t i = 0; i < 4; i++) {
		states[i] = Vec::Load(&fromState[3 - i]).MultiplySubtract(x, fedBack[i]);
	}
	std::array<float, 4> out;
	float outFromX;
	if constexpr (kFull) {
		out = {fromState[6], fromState[5], fromState[4], 2 * keep};
		outFromX = fromX[3];
	}
	else {
		// Its last stage is an allpass: twice its output, less its input. And no stage gets anything from the fourth
		outFromX = 2 * fromX[2] - fromX[1];
		out = {2 * fromState[5] - fromState[4], 2 * fromState[4] - 2 * keep, 4 * keep, 0.f};
	}
	return {.stateFromState = states,
	        .stateFromInput = x * gain,
	        .outFromState = Vec::Load(out.data()).MultiplySubtract(Vec::Load(fedBack.data()), outFromX),
	        .outFromInput = outFromX * gain};
}

/// The cold ladders without resonance or saturation. A sample goes through its last stages next to the one after it
/// going through the first, in the order they run in (FILTER_NO_REORDER).
///
/// Each stage's output is at half its input's scale (halvingStage()), so state i is kept 2^(i + 1) down
template <size_t kStages, size_t kIncrement>
[[gnu::noinline, FILTER_NO_REORDER]] void LpLadderFilter::renderPlain(q31_t* sample, size_t numSamples,
                                                                      LpLadderState& state, q31_t moves) {
	auto& stages = state.stages;
	q31_t s0 = stages[0] >> 1; // Not in an array, so they stay in registers
	q31_t s1 = stages[1] >> 2;
	q31_t s2 = stages[2] >> 3;
	q31_t s3 = kStages == 4 ? stages[3] >> 4 : 0;

	q31_t one = halvingStage(s0, *sample, moves);
	s0 = halvingStageNext(s0, one);
	q31_t two = halvingStage(s1, one, moves);
	s1 = halvingStageNext(s1, two);
	// The last sample of all has none after it to take along
	const q31_t* const end = sample + (numSamples - 1) * kIncrement;
	while (sample != end) {
		const q31_t three = halvingStage(s2, two, moves);
		one = halvingStage(s0, sample[kIncrement], moves);
		s2 = halvingStageNext(s2, three);
		q31_t out;
		if constexpr (kStages == 4) {
			const q31_t four = halvingStage(s3, three, moves);
			s0 = halvingStageNext(s0, one);
			two = halvingStage(s1, one, moves);
			s3 = halvingStageNext(s3, four);
			out = four << 5;
		}
		else {
			// The 12dB ladder's last stage is an allpass
			out = ((three << 2) - two) << 3;
			s0 = halvingStageNext(s0, one);
			two = halvingStage(s1, one, moves);
		}
		*sample = out;
		s1 = halvingStageNext(s1, two);
		sample += kIncrement;
	}
	const q31_t three = halvingStage(s2, two, moves);
	q31_t out = ((three << 2) - two) << 3;
	if constexpr (kStages == 4) {
		const q31_t four = halvingStage(s3, three, moves);
		stages[3] = halvingStageNext(s3, four) << 4;
		out = four << 5;
	}
	*sample = out;
	stages[0] = s0 << 1;
	stages[1] = s1 << 2;
	stages[2] = halvingStageNext(s2, three) << 3;
}

/// The cold ladders with resonance, but without saturation
template <size_t kStages, bool kStereo>
[[gnu::always_inline]] inline void LpLadderFilter::renderLinear(q31_t* sample, size_t numFrames, float m) {
	using Block = FourStep<kStages>;
	if (numFrames >= 16) {
		const float gain = inputGain();
		const Block block{oneStep<kStages>(m, gain, feedbacks<kStages>(gain * resonanceGain()))};
		const size_t inFours = numFrames & ~3;
		if constexpr (kStereo) {
			block.renderStereo(sample, inFours, l.stages, r.stages);
		}
		else {
			block.renderMono(sample, inFours, l.stages);
		}
		sample += inFours * (kStereo ? 2 : 1);
		numFrames -= inFours;
	}
	const q31_t moves = toFixed(m, 0x1p31f);
	for (; numFrames != 0; numFrames--) {
		*sample = runLinear<kStages>(*sample, l, moves);
		sample++;
		if constexpr (kStereo) {
			*sample = runLinear<kStages>(*sample, r, moves);
			sample++;
		}
	}
}

/// A sample of one, directly
template <size_t kStages>
[[gnu::always_inline]] inline q31_t LpLadderFilter::runLinear(q31_t input, LpLadderState& state, q31_t moves) const {
	auto& stages = state.stages;
	q31_t fedBack =
	    multiply_32x32_rshift32_rounded(stages[0], lpf1Feedback)
	    + multiply_32x32_rshift32_rounded(stages[1], lpf2Feedback)
	    + multiply_32x32_rshift32_rounded(stages[2], kStages == 4 ? lpf3Feedback : divideBy1PlusTannedFrequency);
	if constexpr (kStages == 4) {
		fedBack += multiply_32x32_rshift32_rounded(stages[3], divideBy1PlusTannedFrequency);
	}
	q31_t x = input - (multiply_32x32_rshift32_rounded(fedBack << 2, processedResonance) << 3);
	x = multiply_32x32_rshift32_rounded(x, divideByTotalMoveabilityAndProcessedResonance) << 2;
	x = runStage(stages[0], x, moves);
	x = runStage(stages[1], x, moves);
	const q31_t last = runStage(stages[2], x, moves);
	return (kStages == 4 ? runStage(stages[3], last, moves) : 2 * last - x) << 1;
}

/// For FourStepSaturated: the cold ladders' tanh, of the input less what's fed back
struct ColdSaturation {
	static constexpr bool kInputInSum = true;
	static constexpr bool kOversample = false;
	const int32_t* lines;
	Argon<float> input;
	[[gnu::always_inline]] void operator()(q31_t& left, q31_t& right, const q31_t*) const {
		const TanhFromLines<> saturatedL{lines, left};
		const TanhFromLines<> saturatedR{lines, right};
		left = saturatedL;
		right = saturatedR;
	}
};

/// And the drive ladder's, which has a tanh on what's fed back and with kSaturate another one after adding the input
template <bool kSaturate, bool kTwice>
struct DriveSaturation {
	static constexpr bool kInputInSum = false;
	static constexpr bool kOversample = kTwice;
	const int32_t* lines;
	q31_t input;
	q31_t resonance;
	[[gnu::always_inline]] void operator()(q31_t& left, q31_t& right, const q31_t* sample) const {
		const q31_t inL = multiply_32x32_rshift32_rounded(sample[0], input);
		const q31_t inR = multiply_32x32_rshift32_rounded(sample[1], input);
		const TanhFromLines<5> backL{lines, left};
		const TanhFromLines<5> backR{lines, right};
		left = multiply_accumulate_32x32_rshift32_rounded(inL, backL, resonance);
		right = multiply_accumulate_32x32_rshift32_rounded(inR, backR, resonance);
		if constexpr (kSaturate) {
			// Less the 1 that the lines add, as in renderDrive()
			const TanhFromLines<> saturatedL{lines, left - 1};
			const TanhFromLines<> saturatedR{lines, right - 1};
			left = saturatedL;
			right = saturatedR;
		}
		else {
			left <<= 2;
			right <<= 2;
		}
	}
};

template <size_t kStages>
[[gnu::always_inline]] inline void LpLadderFilter::renderSaturatedStereo(q31_t* sample, size_t numFrames, float m) {
	// The stages take the tanh at a 16th, and the tanh the sum at a 64th
	const float gain = inputGain();
	std::array<float, 4> fedBack{};
	std::ranges::copy(feedbacks<kStages>(gain * resonanceGain() / -64), fedBack.begin());
	const float in = (gain + static_cast<float>(morph) * 0x1p-31f) / 64;
	for (LpLadderState* state : {&l, &r}) {
		for (q31_t& stage : state->stages) {
			stage = std::clamp<q31_t>(stage, -(1 << 29), 1 << 29);
		}
	}
	const FourStepSaturated<kStages, ColdSaturation> block{
	    oneStep<kStages>(m, 1.f / 16, {}), Argon<float>::Load(fedBack.data()), {tanhLines(), Argon<float>{in}}};
	block.render(sample, numFrames, l.stages, r.stages);
}

template <bool kSaturate, bool kOversample>
[[gnu::always_inline]] inline void LpLadderFilter::renderDriveStereo(q31_t* sample, size_t numFrames, float m) {
	const float gain = inputGain();
	const std::array<float, 4> fedBack = feedbacks<4>(1.f / 64);
	// See renderDrive()
	constexpr float kIn = kSaturate ? 0x1p26f : 0x1p30f;
	const q31_t in = toFixed(gain + (kSaturate ? static_cast<float>(morph) * 0x1p-31f : 0.f), kIn);
	const q31_t resonance = toFixed(-gain * resonanceGain(), kIn / 16 / 32);
	const int32_t* const lines = tanhLines();
	auto one = oneStep<4>(m, kSaturate ? 1.f / 16 : 1.f, {});
	// The tanh on the way out
	one.outFromState = one.outFromState * (1.f / 16);
	one.outFromInput /= 16;
	const FourStepSaturated<4, DriveSaturation<kSaturate, kOversample>> block{
	    one, Argon<float>::Load(fedBack.data()), {lines, in, resonance}};
	block.render(sample, numFrames, l.stages, r.stages);
	saturateOutput(sample, sample + numFrames * 2);
}

/// The drive ladder's tanh on the way out, four samples at a time so that they don't wait for each other
[[gnu::noinline, FILTER_NO_REORDER]] void LpLadderFilter::saturateOutput(q31_t* sample, const q31_t* end) {
	const int32_t* const lines = tanhLines();
	for (; sample != end; sample += 4) {
		const q31_t in0 = sample[0];
		const q31_t in1 = sample[1];
		const q31_t in2 = sample[2];
		const q31_t in3 = sample[3];
		const TanhFromLines<> out0{lines, in0};
		const TanhFromLines<> out1{lines, in1};
		const TanhFromLines<> out2{lines, in2};
		const TanhFromLines<> out3{lines, in3};
		sample[0] = out0 >> 6;
		sample[1] = out1 >> 6;
		sample[2] = out2 >> 6;
		sample[3] = out3 >> 6;
	}
}

template <bool kStereo>
[[gnu::hot]] void LpLadderFilter::render(q31_t* sample, size_t numFrames) {
	if (numFrames == 0) {
		return;
	}
	const bool saturate = morph > 0 || processedResonance > 510000000;
	// The same for both sides, so that they can share their weights
	const float m = nextMoveability(numFrames);
	// The rest take one channel at a time
	auto eachChannel = [&](auto renderChannel) {
		if (numFrames == 0) {
			return;
		}
		constexpr size_t kIncrement = kStereo ? 2 : 1;
		renderChannel.template operator()<kIncrement>(sample, l);
		if constexpr (kStereo) {
			renderChannel.template operator()<kIncrement>(sample + 1, r);
		}
	};
	// In stereo four steps at a time are quicker. What's left over goes to eachChannel()
	auto inFours = [&]<size_t kStepsPerFrame>(auto renderStereo) {
		if constexpr (kStereo) {
			const size_t numInFours = numFrames & ~3;
			if (numInFours * kStepsPerFrame >= FourStepSaturated<4, ColdSaturation>::kWorthwhile) {
				renderStereo(numInFours);
				sample += numInFours * 2;
				numFrames -= numInFours;
			}
		}
	};
	if (lpfMode == FilterMode::TRANSISTOR_24DB_DRIVE) {
		// Only oversampled with a lot of resonance, which saturates
		if (doOversampling && saturate) {
			inFours.template operator()<2>(
			    [&](size_t numInFours) { renderDriveStereo<true, true>(sample, numInFours, m); });
			eachChannel([&]<size_t kIncrement>(q31_t* start, LpLadderState& state) {
				renderDrive<true, true, kIncrement>(start, numFrames, state, m);
			});
		}
		else if (saturate) {
			inFours.template operator()<1>(
			    [&](size_t numInFours) { renderDriveStereo<true, false>(sample, numInFours, m); });
			eachChannel([&]<size_t kIncrement>(q31_t* start, LpLadderState& state) {
				renderDrive<true, false, kIncrement>(start, numFrames, state, m);
			});
		}
		else {
			inFours.template operator()<1>(
			    [&](size_t numInFours) { renderDriveStereo<false, false>(sample, numInFours, m); });
			eachChannel([&]<size_t kIncrement>(q31_t* start, LpLadderState& state) {
				renderDrive<false, false, kIncrement>(start, numFrames, state, m);
			});
		}
	}
	else if (lpfMode == FilterMode::TRANSISTOR_24DB) {
		if (saturate) {
			inFours.template operator()<1>([&](size_t numInFours) { renderSaturatedStereo<4>(sample, numInFours, m); });
			eachChannel([&]<size_t kIncrement>(q31_t* start, LpLadderState& state) {
				renderSaturated<4, kIncrement>(start, numFrames, state, m);
			});
		}
		else if (feedsBack()) {
			renderLinear<4, kStereo>(sample, numFrames, m);
		}
		else {
			eachChannel([&]<size_t kIncrement>(q31_t* start, LpLadderState& state) {
				renderPlain<4, kIncrement>(start, numFrames, state, toFixed(m, 0x1p31f));
			});
		}
	}
	else if (lpfMode == FilterMode::TRANSISTOR_12DB) {
		if (saturate) {
			inFours.template operator()<1>([&](size_t numInFours) { renderSaturatedStereo<3>(sample, numInFours, m); });
			eachChannel([&]<size_t kIncrement>(q31_t* start, LpLadderState& state) {
				renderSaturated<3, kIncrement>(start, numFrames, state, m);
			});
		}
		else if (feedsBack()) {
			renderLinear<3, kStereo>(sample, numFrames, m);
		}
		else {
			eachChannel([&]<size_t kIncrement>(q31_t* start, LpLadderState& state) {
				renderPlain<3, kIncrement>(start, numFrames, state, toFixed(m, 0x1p31f));
			});
		}
	}
}
} // namespace deluge::dsp::filter
