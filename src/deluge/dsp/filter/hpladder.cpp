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
	const float a = static_cast<float>(output) * 0x1p18f / static_cast<float>(hpfDivideByProcessedResonance);
	state.hpfLastWorkingValue = signed_saturate<24>(static_cast<q31_t>(a));
}

// How doFilter() and doFilterStereo() run the ladder. See the notes in lpladder.cpp, which does the same:
//  - Up to a resonance of about 19 of 50 nothing saturates, so FourStep works out four samples at once.
//  - Above it, renderSaturated() works out what the last two stages will feed back next sample while they run.
//  - With FM (morph) the cutoff moves every sample, which rules out both, so renderFM() goes straight down.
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

/// The way from the sum of the first stage's output and what's fed back to `a`
/// @tparam kSaturation 0 for none (which without FM only a buffer too short for renderLinear() has), 1 for a tanh, 2
/// for an antialiased one
template <int kSaturation>
struct HpLadderFilter::Saturation {
	// The sum's added up at the tanh's scale. The antialiased one is twice as loud, and takes twice as much
	static constexpr int32_t kDown = kSaturation == 2 ? 7 : 6;
	static constexpr float kSum = 0x1p32f / (1 << kDown);
	q31_t last;

	[[gnu::always_inline]] explicit Saturation(const HPLadderState& state) : last(state.hpfLastWorkingValue) {}
	[[gnu::always_inline]] q31_t operator()(const int32_t* lines, q31_t sum) {
		if constexpr (kSaturation == 2) {
			return AntialiasedTanhFromLines{lines, sum, last}.half() >> 2;
		}
		last = sum;
		return kSaturation == 1 ? TanhFromLines<>{lines, sum} >> 4 : signed_saturate<32 - kDown>(sum) << kDown;
	}
	/// At the antialiased tanh's scale, whichever it was
	[[gnu::always_inline]] void finish(HPLadderState& state) const {
		state.hpfLastWorkingValue = kSaturation == 2 ? last : signed_saturate<24>(last >> 1);
	}
};

/// The ladder without FM, in the order it runs in (FILTER_NO_REORDER): one sample's last two stages next to the next
/// one's first stage and tanh. The stages' outputs and states are at half scale (halvingStage())
template <int kSaturation, bool kStereo>
[[gnu::noinline, FILTER_NO_REORDER]] void HpLadderFilter::renderSaturated(q31_t* sample, size_t numFrames) {
	constexpr auto multiply = multiply_32x32_rshift32_rounded;
	constexpr auto accumulate = multiply_accumulate_32x32_rshift32_rounded;
	constexpr size_t kIncrement = kStereo ? 2 : 1;
	constexpr float kSum = Saturation<kSaturation>::kSum;

	const float m = static_cast<float>(std::max(fc, (q31_t)0)) * 0x1p-31f;
	const float keep = 1.f - m;
	const float held = 1.f - 2 * m;
	const float drive = driveGain();
	const float fromHPF3 = drive * hpf3Gain();
	const float fromLPF1 = drive * lpf1Gain();
	const q31_t moves = toFixed(m, 0x1p31f);
	const q31_t in = toFixed(drive, kSum);
	// What the last two stages feed back next sample
	const q31_t next = toFixed(2 * m * (fromHPF3 + keep * fromLPF1), kSum);
	const q31_t nextHPF3 = toFixed(held * fromHPF3 - 2 * m * keep * fromLPF1, kSum * 2);
	const q31_t nextLPF1 = toFixed(held * fromLPF1, kSum * 2);
	const q31_t normalize = hpfDivideByProcessedResonance;
	const int32_t* const lines = tanhLines();

	auto renderChannel = [&](q31_t* sample, HPLadderState& state) __attribute__((always_inline)) {
		q31_t hpf1 = state.hpfHPF1.memory >> 1;
		q31_t hpf3 = state.hpfHPF3.memory >> 1;
		q31_t lpf1 = state.hpfLPF1.memory >> 1;
		Saturation<kSaturation> saturate{state};

		auto firstStage = [&](q31_t input) __attribute__((always_inline)) {
			const q31_t low = halvingStage(hpf1, input, moves);
			hpf1 = halvingStageNext(hpf1, low);
			return input - (low << 1);
		};

		q31_t fedBack = multiply(hpf3, toFixed(fromHPF3, kSum * 2));
		fedBack = accumulate(fedBack, lpf1, toFixed(fromLPF1, kSum * 2));
		q31_t a = saturate(lines, accumulate(fedBack, firstStage(*sample), in));
		for (q31_t* const last = sample + (numFrames - 1) * kIncrement; sample != last; sample += kIncrement) {
			const q31_t input = sample[kIncrement];
			fedBack = multiply(hpf3, nextHPF3);
			const q31_t third = halvingStage(hpf3, a, moves);
			fedBack = accumulate(fedBack, lpf1, nextLPF1);
			const q31_t first = firstStage(input);
			fedBack = accumulate(fedBack, a, next);
			const q31_t fourth = halvingStage(lpf1, a - (third << 1), moves);
			hpf3 = halvingStageNext(hpf3, third);
			const q31_t sum = accumulate(fedBack, first, in);
			const q31_t out = multiply(a, normalize);
			lpf1 = halvingStageNext(lpf1, fourth);
			a = saturate(lines, sum);
			*sample = out << 7;
		}
		const q31_t third = halvingStage(hpf3, a, moves);
		const q31_t fourth = halvingStage(lpf1, a - (third << 1), moves);
		*sample = multiply(a, normalize) << 7;
		state.hpfHPF1.memory = hpf1 << 1;
		state.hpfHPF3.memory = halvingStageNext(hpf3, third) << 1;
		state.hpfLPF1.memory = halvingStageNext(lpf1, fourth) << 1;
		saturate.finish(state);
	};
	renderChannel(sample, l);
	if constexpr (kStereo) {
		renderChannel(sample + 1, r);
	}
}

template <int kSaturation>
struct HpLadderFilter::FMWeights {
	q31_t fc;
	q31_t morph;
	q31_t in;
	q31_t hpf3;
	q31_t lpf1;
	q31_t normalize;
	explicit FMWeights(const HpLadderFilter& f) {
		constexpr float kSum = Saturation<kSaturation>::kSum;
		fc = f.fc;
		morph = f.morph_;
		in = toFixed(f.driveGain(), kSum);
		hpf3 = toFixed(f.driveGain() * f.hpf3Gain(), kSum * 2);
		lpf1 = toFixed(f.driveGain() * f.lpf1Gain(), kSum * 2);
		normalize = f.hpfDivideByProcessedResonance;
	}
};

/// One channel with FM. As in renderSaturated(), its stages are at half scale
template <int kSaturation>
struct HpLadderFilter::FMChannel {
	Saturation<kSaturation> saturate;
	q31_t hpf1;
	q31_t hpf3;
	q31_t lpf1;
	q31_t dc;

	[[gnu::always_inline]] explicit FMChannel(const HPLadderState& state)
	    : saturate(state), hpf1(state.hpfHPF1.memory >> 1), hpf3(state.hpfHPF3.memory >> 1),
	      lpf1(state.hpfLPF1.memory >> 1), dc(state.dcBlocker.memory >> 1) {}

	[[gnu::always_inline]] q31_t run(q31_t input, const FMWeights<kSaturation>& w, const int32_t* lines) {
		constexpr auto multiply = multiply_32x32_rshift32_rounded;
		constexpr auto accumulate = multiply_accumulate_32x32_rshift32_rounded;
		// The FM can't take the cutoff below 0. A negative cutoff makes the one-pole stages unstable and they grow
		// away from their input instead of following it. With the frequency knob low there's too little positive
		// cutoff in the rest of the cycle to bring them back, and the output runs off to a large negative offset
		// which clips everything after it.
		const q31_t moves = std::max(accumulate(w.fc, input << 4, w.morph), q31_t{0});
		q31_t sum = multiply(hpf3, w.hpf3);
		const q31_t first = halvingStage(hpf1, input, moves);
		sum = accumulate(sum, lpf1, w.lpf1);
		sum = accumulate(sum, input - (first << 1), w.in);
		hpf1 = halvingStageNext(hpf1, first);
		const q31_t a = saturate(lines, sum);
		const q31_t third = halvingStage(hpf3, a, moves);
		q31_t out = multiply(a, w.normalize);
		hpf3 = halvingStageNext(hpf3, third);
		const q31_t fourth = halvingStage(lpf1, a - (third << 1), moves);
		out <<= 7;
		lpf1 = halvingStageNext(lpf1, fourth);
		// The FM opens the cutoff on one half of the wave only, so the stages follow that half's peaks and the
		// output sits off centre by about as much. Take that out with a fixed highpass well below the audible
		// range.
		q31_t constexpr dc_blocker_fc = 1530000; // tan(pi * 10Hz / 44100Hz), q31
		const q31_t offset = halvingStage(dc, out, dc_blocker_fc);
		dc = halvingStageNext(dc, offset);
		return out - (offset << 1);
	}

	[[gnu::always_inline]] void finish(HPLadderState& state) const {
		saturate.finish(state);
		state.hpfHPF1.memory = hpf1 << 1;
		state.hpfHPF3.memory = hpf3 << 1;
		state.hpfLPF1.memory = lpf1 << 1;
		state.dcBlocker.memory = dc << 1;
	}
};

template <int kSaturation, bool kStereo>
[[gnu::noinline, FILTER_NO_REORDER]] void HpLadderFilter::renderFM(q31_t* sample, size_t numFrames) {
	// Local copies, as storing a sample could otherwise be changing any of the members
	const FMWeights<kSaturation> weights{*this};
	const int32_t* const lines = tanhLines();
	constexpr size_t kIncrement = kStereo ? 2 : 1;
	// One side after the other, as there aren't the registers for both
	auto renderChannel = [&](q31_t* sample, HPLadderState& state) __attribute__((always_inline)) {
		FMChannel<kSaturation> channel{state};
		for (q31_t* const end = sample + numFrames * kIncrement; sample != end; sample += kIncrement) {
			*sample = channel.run(*sample, weights, lines);
		}
		channel.finish(state);
	};
	renderChannel(sample, l);
	if constexpr (kStereo) {
		renderChannel(sample + 1, r);
	}
}
} // namespace deluge::dsp::filter
