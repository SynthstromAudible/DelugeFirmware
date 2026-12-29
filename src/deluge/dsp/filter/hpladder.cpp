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
#include "dsp/filter/hpladder.h"
#include "dsp/filter/four_step.h"
#include "dsp/filter/ladder_components.h"
#include <algorithm>
#include <array>

namespace deluge::dsp::filter {

q31_t HpLadderFilter::setConfig(q31_t hpfFrequency, q31_t hpfResonance, FilterMode lpfMode, q31_t lpfMorph,
                                q31_t filterGain) {
	int32_t extraFeedback = 1200000000;
	morph_ = lpfMorph;
	curveFrequency(hpfFrequency);

	int32_t resonanceUpperLimit = 536870911;
	int32_t resonance = ONE_Q31 - (std::min(hpfResonance, resonanceUpperLimit) << 2); // Limits it

	resonance = multiply_32x32_rshift32_rounded(resonance, resonance) << 1;

	// ONE_Q31 - rawResonance2; // Always between 0 and 2. 1 represented as 1073741824
	hpfProcessedResonance = ONE_Q31 - resonance;

	hpfProcessedResonance = std::max(hpfProcessedResonance, (int32_t)134217728); // Set minimum resonance amount

	int32_t hpfProcessedResonanceUnaltered = hpfProcessedResonance;

	// Extra feedback
	hpfProcessedResonance = multiply_32x32_rshift32(hpfProcessedResonance, extraFeedback) << 1;

	hpfDivideByProcessedResonance = (q31_t)(2147483648.0 / (double)(hpfProcessedResonance >> (23)));

	// 1 = 536870912
	int32_t moveabilityTimesProcessedResonance = multiply_32x32_rshift32(hpfProcessedResonanceUnaltered, fc);

	// 1 = 268435456
	int32_t moveabilitySquaredTimesProcessedResonance = multiply_32x32_rshift32(moveabilityTimesProcessedResonance, fc);

	hpfHPF3Feedback = -multiply_32x32_rshift32_rounded(fc, divideBy1PlusTannedFrequency);
	hpfLPF1Feedback = divideBy1PlusTannedFrequency >> 1;

	uint32_t toDivideBy =
	    ((int32_t)268435456 - (moveabilityTimesProcessedResonance >> 1) + moveabilitySquaredTimesProcessedResonance);
	divideByTotalMoveability = (int32_t)((double)hpfProcessedResonance * 67108864.0 / (double)toDivideBy);

	hpfDoAntialiasing = (hpfProcessedResonance > 900000000);

	// Adjust volume for HPF resonance
	q31_t rawResonance = std::min(hpfResonance, (q31_t)ONE_Q31 >> 2) << 2;
	q31_t squared = multiply_32x32_rshift32(rawResonance, rawResonance) << 1;

	// Make bigger to have more of a volume cut happen at high resonance
	squared = (multiply_32x32_rshift32(squared, squared) >> 4) * 19;
	filterGain = multiply_32x32_rshift32(filterGain, ONE_Q31 - squared) << 1;

	return filterGain;
}

void HpLadderFilter::settle(::StereoSample offset, ::StereoSample output) {
	auto settleOne = [&](HPLadderState& state, q31_t offset, q31_t output) {
		state.reset();
		state.hpfHPF1.memory = offset;
		rememberOutput(state, output);
	};
	settleOne(l, offset.l, output.l);
	settleOne(r, offset.r, output.r);
	dryFade = 0;
}

/// The antialiased tanh starts from what the last sample was going into it. Without saturation that's what came out,
/// before the normalization
void HpLadderFilter::rememberOutput(HPLadderState& state, q31_t output) const {
	const float a = static_cast<float>(output) * 0x1p25f / static_cast<float>(hpfDivideByProcessedResonance);
	state.hpfLastWorkingValue = (uint32_t)lshiftAndSaturate<2>(static_cast<q31_t>(a)) + 2147483648u;
}

// How doFilter() and doFilterStereo() run the ladder. See the notes in lpladder.cpp, which does the same:
//  - Up to a resonance of about 19 of 50 nothing saturates, so FourStep works out four samples at once.
//  - Above it, renderSaturated() works out what the last two stages will feed back next sample while they run.
//  - With FM (morph) the cutoff moves every sample, which rules out both, so doFMSample() goes straight down.
//
// In what follows `a` is the ladder's middle, what goes into the last two stages:
//   first = input - lowpass(input),  a = saturate(drive * (first + fed back)),  output = a * normalization
[[gnu::hot]] void HpLadderFilter::doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	if (sampleIncrement == 1) {
		render<false>(startSample, endSample - startSample);
	}
	else {
		for (; startSample < endSample; startSample += sampleIncrement) {
			render<false>(startSample, 1);
		}
	}
}
// filter an interleaved stereo buffer
[[gnu::hot]] void HpLadderFilter::doFilterStereo(q31_t* startSample, q31_t* endSample) {
	render<true>(startSample, (endSample - startSample) >> 1);
}

template <bool kStereo>
[[gnu::hot]] void HpLadderFilter::render(q31_t* sample, size_t numFrames) {
	if (numFrames == 0) {
		return;
	}
	// For less than this the weights cost more than they save
	constexpr size_t kWorthwhile = kStereo ? 16 : 32;
	if (morph_ == 0 && isLinear() && numFrames >= kWorthwhile && (numFrames & 3) == 0) {
		renderLinear<kStereo>(sample, numFrames);
		return;
	}
	auto withSaturation = [&]<int kSaturation>() {
		if (morph_ != 0) {
			renderFM<kSaturation, kStereo>(sample, numFrames);
		}
		else {
			renderSaturated<kSaturation, kStereo>(sample, numFrames);
		}
	};
	if (hpfProcessedResonance > 900000000) {
		withSaturation.template operator()<2>();
	}
	else if (!isLinear()) {
		withSaturation.template operator()<1>();
	}
	else {
		withSaturation.template operator()<0>();
	}
}

template <bool kStereo>
[[gnu::always_inline]] inline void HpLadderFilter::renderLinear(q31_t* sample, size_t numFrames) {
	using Vec = Argon<float>;
	const float m = static_cast<float>(std::max(fc, (q31_t)0)) * 0x1p-31f;
	const float keep = 1.f - m;
	const float drive = driveGain();
	const float out = static_cast<float>(hpfDivideByProcessedResonance) * 0x1p-25f;
	// a, from the states and the input
	const std::array<float, 4> middle{-drive * keep, drive * hpf3Gain(), drive * lpf1Gain(), 0.f};
	const float middleFromInput = drive * keep;
	// The first stage only follows the input, and the other two take a
	const float toHPF3 = 2 * m;
	const float toLPF1 = 2 * m * keep;
	const float held = 1.f - 2 * m;
	const std::array<float, 4> fromMiddle{0.f, toHPF3, toLPF1, 0.f};
	const std::array<float, 4> fromInput{2 * m, toHPF3 * middleFromInput, toLPF1 * middleFromInput, 0.f};
	const std::array<std::array<float, 4>, 3> kept{
	    {{held, 0.f, 0.f, 0.f}, {0.f, held, -toLPF1, 0.f}, {0.f, 0.f, held, 0.f}}};
	const Vec takes = Vec::Load(fromMiddle.data());

	const FourStep<3> block{{
	    .stateFromState = {Vec::Load(kept[0].data()).MultiplyAdd(takes, middle[0]),
	                       Vec::Load(kept[1].data()).MultiplyAdd(takes, middle[1]),
	                       Vec::Load(kept[2].data()).MultiplyAdd(takes, middle[2]), Vec{0.f}},
	    .stateFromInput = Vec::Load(fromInput.data()),
	    .outFromState = Vec::Load(middle.data()) * out,
	    .outFromInput = middleFromInput * out,
	}};
	std::array<q31_t, 4> left{l.hpfHPF1.memory, l.hpfHPF3.memory, l.hpfLPF1.memory, 0};
	auto finish = [&](HPLadderState& state, const std::array<q31_t, 4>& from, q31_t last) {
		state.hpfHPF1.memory = from[0];
		state.hpfHPF3.memory = from[1];
		state.hpfLPF1.memory = from[2];
		rememberOutput(state, last);
	};
	if constexpr (kStereo) {
		std::array<q31_t, 4> right{r.hpfHPF1.memory, r.hpfHPF3.memory, r.hpfLPF1.memory, 0};
		block.renderStereo(sample, numFrames, left, right);
		finish(l, left, sample[numFrames * 2 - 2]);
		finish(r, right, sample[numFrames * 2 - 1]);
	}
	else {
		block.renderMono(sample, numFrames, left);
		finish(l, left, sample[numFrames - 1]);
	}
}

/// One channel of the ladder without FM
template <int kSaturation>
struct HpLadderFilter::Saturated {
	struct Weights {
		static constexpr float kSum = 0x1p32f / 16; // The sum that makes a is added up at a 16th
		q31_t moves;
		q31_t in;
		// What the last two stages feed back, now and next sample
		q31_t hpf3;
		q31_t lpf1;
		q31_t next;
		q31_t nextHPF3;
		q31_t nextLPF1;
		q31_t normalize;

		explicit Weights(const HpLadderFilter& f) {
			const float m = static_cast<float>(std::max(f.fc, (q31_t)0)) * 0x1p-31f;
			const float keep = 1.f - m;
			const float held = 1.f - 2 * m;
			const float drive = f.driveGain();
			const float fromHPF3 = drive * f.hpf3Gain();
			const float fromLPF1 = drive * f.lpf1Gain();
			moves = toFixed(m, 0x1p31f);
			in = toFixed(drive, kSum);
			hpf3 = toFixed(fromHPF3, kSum);
			lpf1 = toFixed(fromLPF1, kSum);
			next = toFixed(2 * m * (fromHPF3 + keep * fromLPF1), kSum);
			nextHPF3 = toFixed(held * fromHPF3 - 2 * m * keep * fromLPF1, kSum);
			nextLPF1 = toFixed(held * fromLPF1, kSum);
			normalize = f.hpfDivideByProcessedResonance;
		}
	};

	q31_t hpf1;
	q31_t hpf3;
	q31_t lpf1;
	uint32_t lastWorkingValue;
	q31_t fedBack;
	q31_t sum = 0;

	[[gnu::always_inline]] Saturated(const HPLadderState& state, const Weights& w)
	    : hpf1(state.hpfHPF1.memory), hpf3(state.hpfHPF3.memory), lpf1(state.hpfLPF1.memory),
	      lastWorkingValue(state.hpfLastWorkingValue),
	      fedBack(multiply_accumulate_32x32_rshift32_rounded(multiply_32x32_rshift32_rounded(hpf3, w.hpf3), lpf1,
	                                                         w.lpf1)) {}

	/// What goes into the last two stages
	[[gnu::always_inline]] q31_t middle(q31_t input, const Weights& w) {
		const q31_t first = input - runStage(hpf1, input, w.moves);
		sum = multiply_accumulate_32x32_rshift32_rounded(fedBack, first, w.in);
		if constexpr (kSaturation == 2) {
			return tanhAntialiased<4>(sum, lastWorkingValue);
		}
		return kSaturation == 1 ? tanhShifted<4 + 2>(sum) >> 4 : sum << 4;
	}
	/// Has to come before both the last two stages' run on the same `a` and the next sample's middle()
	[[gnu::always_inline]] void feedBack(q31_t a, const Weights& w) {
		fedBack = multiply_accumulate_32x32_rshift32_rounded(multiply_32x32_rshift32_rounded(hpf3, w.nextHPF3), lpf1,
		                                                     w.nextLPF1);
		fedBack = multiply_accumulate_32x32_rshift32_rounded(fedBack, a, w.next);
	}
	[[gnu::always_inline]] q31_t lastStages(q31_t a, const Weights& w) {
		runStage(lpf1, a - runStage(hpf3, a, w.moves), w.moves);
		return multiply_32x32_rshift32_rounded(a, w.normalize) << 7;
	}

	[[gnu::always_inline]] void finish(HPLadderState& state) const {
		state.hpfHPF1.memory = hpf1;
		state.hpfHPF3.memory = hpf3;
		state.hpfLPF1.memory = lpf1;
		state.hpfLastWorkingValue =
		    kSaturation == 2 ? lastWorkingValue : (uint32_t)lshiftAndSaturate<4 + 2>(sum) + 2147483648u;
	}
};

/// @tparam kSaturation 0 for none (which only a buffer too short for renderLinear() has here), 1 for a tanh, 2 for an
/// antialiased one
template <int kSaturation, bool kStereo>
[[gnu::always_inline]] inline void HpLadderFilter::renderSaturated(q31_t* sample, size_t numFrames) {
	using Channel = Saturated<kSaturation>;
	const typename Channel::Weights weights{*this};
	constexpr size_t kIncrement = kStereo ? 2 : 1;
	auto renderChannel = [&](q31_t* start, HPLadderState& state) [[gnu::always_inline]] {
		const typename Channel::Weights w = weights;
		Channel channel{state, w};
		q31_t* const last = start + (numFrames - 1) * kIncrement;
		q31_t a = channel.middle(*start, w);
		for (; start != last; start += kIncrement) {
			// One sample's last stages run next to the next one's tanh
			channel.feedBack(a, w);
			q31_t nextA = channel.middle(start[kIncrement], w);
			*start = channel.lastStages(a, w);
			a = nextA;
		}
		*start = channel.lastStages(a, w);
		channel.finish(state);
	};
	renderChannel(sample, l);
	if constexpr (kStereo) {
		renderChannel(sample + 1, r);
	}
}

template <int kSaturation, bool kStereo>
[[gnu::always_inline]] inline void HpLadderFilter::renderFM(q31_t* sample, size_t numFrames) {
	// Local copies, as storing a sample could otherwise be changing any of the members
	const Coeffs c = getCoeffs();
	HPLadderState left = l;
	q31_t* const end = sample + numFrames * (kStereo ? 2 : 1);
	if constexpr (kStereo) {
		HPLadderState right = r;
		for (; sample != end; sample += 2) {
			sample[0] = doFMSample<kSaturation>(sample[0], left, c);
			sample[1] = doFMSample<kSaturation>(sample[1], right, c);
		}
		r = right;
	}
	else {
		for (; sample != end; sample++) {
			*sample = doFMSample<kSaturation>(*sample, left, c);
		}
	}
	l = left;
}

template <int kSaturation>
[[gnu::always_inline]] inline q31_t HpLadderFilter::doFMSample(q31_t input, HPLadderState& state, const Coeffs& c) {
	// The FM can't take the cutoff below 0. A negative cutoff makes the one-pole stages unstable and they grow away
	// from their input instead of following it. With the frequency knob low there's too little positive cutoff in the
	// rest of the cycle to bring them back, and the output runs off to a large negative offset which clips everything
	// after it.
	q31_t constexpr lower_limit = 0;
	q31_t temp_fc = std::max(multiply_accumulate_32x32_rshift32_rounded(c.fc, input << 4, c.morph), lower_limit);

	q31_t firstHPFOutput = input - state.hpfHPF1.doFilter(input, temp_fc);

	q31_t feedbacksValue =
	    state.hpfHPF3.getFeedbackOutput(c.hpfHPF3Feedback) + state.hpfLPF1.getFeedbackOutput(c.hpfLPF1Feedback);

	q31_t a = lshiftAndSaturate<4 + 1>(
	    multiply_32x32_rshift32_rounded(c.divideByTotalMoveability, firstHPFOutput + feedbacksValue));

	// Only saturate / anti-alias if lots of resonance
	if constexpr (kSaturation == 2) {
		a = tanhAntialiased<0>(a, state.hpfLastWorkingValue);
	}
	else {
		state.hpfLastWorkingValue = (uint32_t)lshiftAndSaturate<2>(a) + 2147483648u;
		if constexpr (kSaturation == 1) {
			a = tanhShifted<2>(a) >> 4;
		}
	}

	state.hpfLPF1.doFilter(a - state.hpfHPF3.doFilter(a, temp_fc), temp_fc);

	// Normalization
	a = multiply_32x32_rshift32_rounded(a, c.hpfDivideByProcessedResonance) << (8 - 1);

	// The FM opens the cutoff on one half of the wave only, so the stages follow that half's peaks and the output sits
	// off centre by about as much. Take that out with a fixed highpass well below the audible range.
	q31_t constexpr dc_blocker_fc = 1530000; // tan(pi * 10Hz / 44100Hz), q31
	return a - state.dcBlocker.doFilter(a, dc_blocker_fc);
}
} // namespace deluge::dsp::filter
