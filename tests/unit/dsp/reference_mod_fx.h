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

/// @file
/// @brief Test-local reference for the comb-filter mod FX (flanger, chorus, phaser, stereo chorus, warble and
/// dimension): the app's mod FX processor, copied line for line. The kernel is
/// held bit-exact to it.
///
/// @ref deluge::dsp::test::ReferenceModFx differs from it only where the test has no firmware around it:
///  - the two unpatched param reads (offset, feedback) are arguments, and `AudioEngine::renderInStereo` is the
///    `stereo` argument;
///  - the ring is an owned array with a `held` flag, where the firmware holds a heap pointer;
///  - the LFO is a copy of the sine, triangle and warbler waves of `deluge.instruments.classic.audio.modulation`'s
///  `:lfo` with the variant's re-seat rule;
///  - every add or subtract that can wrap is a wrapping one, so the spec's signed-overflow sanitizer sees the same
///    two's-complement result the target computes;
///  - the warbler's distance to its target saturates, where the app's wraps and pulls away from a target more than
///    2^31 off: the one change from the legacy arithmetic.

#pragma once

#include "definitions_cxx.hpp"
#include "raw_frame.h"
#include "raw_words.h"
#include "util/synth_noise.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <variant>
import deluge.dsp.core;
import deluge.dsp.fixed.bandlimited;
import deluge.dsp.fixed.osc;

namespace deluge::dsp::test {

/// @brief The LFO waves mod FX uses, copied from `lfo_wave` (`deluge.instruments.classic.audio.modulation`'s `:lfo`)
/// with its phase and block conventions.
namespace ref_lfo_wave {

struct Sine {
	int32_t render(uint32_t& phase, uint32_t phase_increment, int32_t num_samples) {
		int32_t value = deluge::dsp::fixed::kSineTable.value(phase);
		phase += phase_increment * num_samples;
		return value;
	}
};

struct Triangle {
	int32_t render(uint32_t& phase, uint32_t phase_increment, int32_t num_samples) {
		int32_t value = deluge::dsp::fixed::triangle(phase);
		phase += phase_increment * num_samples;
		return value;
	}
};

struct Warbler {
	int32_t held_value_ = 0;
	int32_t target_ = 0;
	int32_t speed_ = 0;
	int32_t render(uint32_t& phase, uint32_t phase_increment, int32_t num_samples) {
		phase_increment *= 2; // the warbler sweeps at twice the configured rate
		if (phase + phase_increment * num_samples < phase) {
			target_ = deluge::synth_noise.next();
			speed_ = 0;
		}
		// Fixed: the distance saturates, so a target more than 2^31 away pulls toward it; the legacy wrapping
		// subtract pulled away.
		int32_t distance_to_target = subtract_saturate(target_, held_value_);
		speed_ =
		    wrapping_add(speed_, num_samples * (multiply_32x32_rshift32(distance_to_target, phase_increment >> 8)));
		held_value_ = add_saturate(held_value_, speed_);
		phase += phase_increment * num_samples;
		return held_value_;
	}
};

} // namespace ref_lfo_wave

/// @brief The classic `Lfo` (`deluge.instruments.classic.audio.modulation`) reduced to the waves mod FX renders.
class ReferenceLfo {
public:
	/// @return The variant index of @p type: the same order as `LfoWave`'s, restricted to the waves mod FX uses.
	[[nodiscard]] static constexpr std::size_t wave_index(LFOType type) {
		switch (type) {
		case LFOType::Triangle:
			return 1;
		case LFOType::Warbler:
			return 2;
		default:
			return 0;
		}
	}

	/// @brief Renders one block, re-seating the wave on a change of type.
	int32_t render(int32_t num_samples, LFOType wave_type, uint32_t phase_increment) {
		selectWave(wave_type);
		return std::visit([&](auto& wave) { return wave.render(phase_, phase_increment, num_samples); }, wave_);
	}

	/// @brief Advances the phase without rendering.
	void tick(int32_t num_samples, uint32_t phase_increment) { phase_ += phase_increment * num_samples; }

	[[nodiscard]] uint32_t phase() const { return phase_; }

private:
	void emplaceWave(LFOType type) {
		switch (wave_index(type)) {
		case 1:
			wave_.emplace<ref_lfo_wave::Triangle>();
			break;
		case 2:
			wave_.emplace<ref_lfo_wave::Warbler>();
			break;
		default:
			wave_.emplace<ref_lfo_wave::Sine>();
			break;
		}
	}
	void selectWave(LFOType type) {
		if (wave_.index() != wave_index(type)) {
			emplaceWave(type);
		}
	}

	uint32_t phase_ = 0;
	std::variant<ref_lfo_wave::Sine, ref_lfo_wave::Triangle, ref_lfo_wave::Warbler> wave_{};
};

/// @brief The app's mod FX processor, copied line for line: what the kernel must match.
class ReferenceModFx {
public:
	/// @brief How many adds and subtracts have wrapped since the last @ref reset_wraps.
	static inline std::size_t wraps = 0;
	static void reset_wraps() { wraps = 0; }

	RawFrame phaserMemory{0, 0};
	std::array<RawFrame, kNumAllpassFiltersPhaser> allpassMemory{};
	std::array<RawFrame, kModFXBufferSize> ring{};
	bool held{false};
	uint16_t modFXBufferWriteIndex{0};
	uint32_t samplesWithoutInput{0}; // Rendered since sound last came in
	ReferenceLfo modFXLFO;
	ReferenceLfo modFXLFOStereo;

	/// NOT GRAIN! - this only does the comb filter based mod fx
	void processModFX(std::span<RawFrame> buffer, const ModFxType& modFXType, int32_t modFXRate, int32_t modFXDepth,
	                  int32_t* postFXVolume, int32_t modFXOffset, int32_t modFXFeedback, bool stereo,
	                  bool anySoundComingIn) {
		// How long the comb mod FX ring on once their input stops (main #5385)
		constexpr int32_t kModFXTailSamplesWithoutFeedback = 20 * 44;
		constexpr int32_t kModFXTailSamplesWithFeedback = 90 * 441;
		if (anySoundComingIn) {
			samplesWithoutInput = 0;
		}
		else if (samplesWithoutInput < kModFXTailSamplesWithFeedback) {
			samplesWithoutInput += buffer.size();
		}
		if (modFXType != ModFxType::None) {

			LFOType modFXLFOWaveType{};
			int32_t modFXDelayOffset{};
			int32_t thisModFXDelayDepth{};
			int32_t feedback{};

			if (modFXType == ModFxType::Flanger || modFXType == ModFxType::Phaser || modFXType == ModFxType::Warble) {

				setupModFXWFeedback(modFXType, modFXDepth, postFXVolume, modFXOffset, modFXFeedback, modFXLFOWaveType,
				                    modFXDelayOffset, thisModFXDelayDepth, feedback);
			}
			else if (modFXType == ModFxType::Chorus || modFXType == ModFxType::ChorusStereo
			         || modFXType == ModFxType::Dimension) {
				setupChorus(modFXType, modFXDepth, postFXVolume, modFXOffset, modFXLFOWaveType, modFXDelayOffset,
				            thisModFXDelayDepth);
			}

			// Once no sound has come in for longer than the tail rings, there's nothing left to render. (Still set up
			// above, as that sets the volume of what follows, e.g. delay repeats, to match the level while sound was
			// coming in.)
			bool hasFeedback =
			    (modFXType == ModFxType::Flanger || modFXType == ModFxType::Phaser || modFXType == ModFxType::Warble);
			if (!anySoundComingIn
			    && samplesWithoutInput
			           > (hasFeedback ? kModFXTailSamplesWithFeedback : kModFXTailSamplesWithoutFeedback)) {
				return;
			}

			switch (modFXType) {

			case ModFxType::None:
				break;
			case ModFxType::Flanger:
				processModFXBuffer<ModFxType::Flanger>(buffer, modFXRate, modFXDepth, modFXLFOWaveType,
				                                       modFXDelayOffset, thisModFXDelayDepth, feedback, stereo);
				break;
			case ModFxType::Chorus:
				processModFXBuffer<ModFxType::Chorus>(buffer, modFXRate, modFXDepth, modFXLFOWaveType, modFXDelayOffset,
				                                      thisModFXDelayDepth, feedback, stereo);
				break;
			case ModFxType::Phaser:
				processModFXBuffer<ModFxType::Phaser>(buffer, modFXRate, modFXDepth, modFXLFOWaveType, modFXDelayOffset,
				                                      thisModFXDelayDepth, feedback, stereo);
				break;
			case ModFxType::ChorusStereo:
				processModFXBuffer<ModFxType::ChorusStereo>(buffer, modFXRate, modFXDepth, modFXLFOWaveType,
				                                            modFXDelayOffset, thisModFXDelayDepth, feedback, stereo);
				break;
			case ModFxType::Warble:
				processModFXBuffer<ModFxType::Warble>(buffer, modFXRate, modFXDepth, modFXLFOWaveType, modFXDelayOffset,
				                                      thisModFXDelayDepth, feedback, stereo);
				break;
			case ModFxType::Grain:
				break;
			case ModFxType::Dimension:
				processModFXBuffer<ModFxType::Dimension>(buffer, modFXRate, modFXDepth, modFXLFOWaveType,
				                                         modFXDelayOffset, thisModFXDelayDepth, feedback, stereo);
				break;
			}
		}
	}

	void resetMemory() {
		if (held) {
			ring.fill(RawFrame{0, 0});
		}

		else {
			allpassMemory.fill(RawFrame{0, 0});
			phaserMemory = RawFrame{0, 0};
		}
	}

	void setupBuffer() {
		if (!held) {
			held = true;
			ring.fill(RawFrame{0, 0});
		}
	}
	void disableBuffer() { held = false; }
	void tickLFO(int32_t numSamples, int32_t phaseIncrement) {
		// Do Mod FX
		modFXLFO.tick(numSamples, phaseIncrement);
	}

private:
	/// @return @p a + @p b, wrapping, counted in @ref wraps when it wraps.
	[[nodiscard]] static int32_t add(int32_t a, int32_t b) {
		wraps += static_cast<std::size_t>(static_cast<int64_t>(a) + b != static_cast<int64_t>(wrapping_add(a, b)));
		return wrapping_add(a, b);
	}
	/// @return @p a - @p b, wrapping, counted in @ref wraps when it wraps.
	[[nodiscard]] static int32_t sub(int32_t a, int32_t b) {
		wraps += static_cast<std::size_t>(static_cast<int64_t>(a) - b != static_cast<int64_t>(wrapping_sub(a, b)));
		return wrapping_sub(a, b);
	}

	void setupChorus(const ModFxType& modFXType, int32_t modFXDepth, int32_t* postFXVolume, int32_t modFXOffset,
	                 LFOType& modFXLFOWaveType, int32_t& modFXDelayOffset, int32_t& thisModFXDelayDepth) const {
		modFXDelayOffset = multiply_32x32_rshift32(kModFXMaxDelay, (modFXOffset >> 1) + 1073741824);
		thisModFXDelayDepth = multiply_32x32_rshift32(modFXDelayOffset, modFXDepth) << 2;
		if (modFXType == ModFxType::Dimension) {
			modFXLFOWaveType = LFOType::Triangle;
		}
		else {
			modFXLFOWaveType = LFOType::Sine;
		}

		*postFXVolume = multiply_32x32_rshift32(*postFXVolume, 1518500250) << 1; // Divide by sqrt(2)
	}

	/// flanger, phaser, warble - generally any modulated delay tap based effect with feedback
	void setupModFXWFeedback(const ModFxType& modFXType, int32_t modFXDepth, int32_t* postFXVolume, int32_t modFXOffset,
	                         int32_t modFXFeedback, LFOType& modFXLFOWaveType, int32_t& modFXDelayOffset,
	                         int32_t& thisModFXDelayDepth, int32_t& feedback) const {
		int32_t a = modFXFeedback >> 1;
		int32_t b = 2147483647 - ((a + 1073741824) >> 2) * 3;
		int32_t c = multiply_32x32_rshift32(b, b);
		int32_t d = multiply_32x32_rshift32(b, c);

		feedback = wrapping_sub(INT32_MIN, d << 2); // 2^31 - (d << 2), mod 2^32

		// Adjust volume for flanger feedback
		int32_t squared = multiply_32x32_rshift32(feedback, feedback) << 1;
		int32_t squared2 = multiply_32x32_rshift32(squared, squared) << 1;
		squared2 = multiply_32x32_rshift32(squared2, squared) << 1;
		squared2 = (multiply_32x32_rshift32(squared2, squared2) >> 4)
		           * 23; // 22 // Make bigger to have more of a volume cut happen at high resonance
		//*postFXVolume = (multiply_32x32_rshift32(*postFXVolume, 2147483647 - squared2) >> 1) * 3;
		*postFXVolume = multiply_32x32_rshift32(*postFXVolume, 2147483647 - squared2);

		if (modFXType == ModFxType::Flanger) {
			*postFXVolume <<= 1;
			modFXDelayOffset = kFlangerOffset;
			thisModFXDelayDepth = kFlangerAmplitude;
			modFXLFOWaveType = LFOType::Triangle;
		}
		else if (modFXType == ModFxType::Warble) {
			*postFXVolume <<= 1;
			modFXDelayOffset = kFlangerOffset;
			modFXDelayOffset += multiply_32x32_rshift32(kFlangerOffset, modFXOffset);
			thisModFXDelayDepth = multiply_32x32_rshift32(modFXDelayOffset, modFXDepth) << 1;
			modFXLFOWaveType = LFOType::Warbler;
		}

		else { // Phaser
			modFXLFOWaveType = LFOType::Sine;
		}
	}

	// not grain!
	template <ModFxType modFXType>
	void processModFXBuffer(std::span<RawFrame> buffer, int32_t modFXRate, int32_t modFXDepth,
	                        LFOType& modFXLFOWaveType, int32_t modFXDelayOffset, int32_t thisModFXDelayDepth,
	                        int32_t feedback, bool stereo) {
		if constexpr (modFXType == ModFxType::Phaser) {
			for (RawFrame& sample : buffer) {
				int32_t lfo = modFXLFO.render(1, modFXLFOWaveType, modFXRate);
				sample = processOnePhaserSample(sample, modFXDepth, feedback, lfo);
			}
			return;
		}

		if (!held) {
			// The buffer could not be allocated this block (the caller retries every block): pass the signal
			// through, as with the effect off.
			return;
		}

		for (RawFrame& sample : buffer) {
			auto [lfo1, lfo2] = processModLFOs<modFXType>(modFXRate, modFXLFOWaveType);
			sample = stereo ? processOneModFXSample<modFXType, true>(sample, modFXDelayOffset, thisModFXDelayDepth,
			                                                         feedback, lfo1, lfo2)
			                : processOneModFXSample<modFXType, false>(sample, modFXDelayOffset, thisModFXDelayDepth,
			                                                          feedback, lfo1, sub(0, lfo1));
		}
	}

	template <ModFxType modFXType>
	std::pair<int32_t, int32_t> processModLFOs(int32_t modFXRate, LFOType modFXLFOWaveType) {
		int32_t lfo1 = modFXLFO.render(1, modFXLFOWaveType, modFXRate);
		int32_t lfo2 = 0;
		// anymore and they get audibly out of sync, this just sounds wobblier
		constexpr int32_t width = 0.97 * kOneQ31;
		if constexpr (modFXType == ModFxType::Warble) {
			// this needs a second lfo because it's a random process - we can't flip it to make a second sample but
			// these will always be different anyway

			lfo2 = modFXLFOStereo.render(1, modFXLFOWaveType, multiply_32x32_rshift32(modFXRate, width) << 1);
		}
		else {
			lfo2 = sub(0, lfo1);
		}
		return {lfo1, lfo2};
	}

	template <ModFxType modFXType, bool stereo>
	RawFrame processOneModFXSample(RawFrame sample, int32_t modFXDelayOffset, int32_t thisModFXDelayDepth,
	                               int32_t feedback, int32_t lfoOutput, int32_t lfo2Output) {
		int32_t delayTime = multiply_32x32_rshift32(lfoOutput, thisModFXDelayDepth) + modFXDelayOffset;

		int32_t strength2 = (delayTime & 65535) << 15;
		int32_t strength1 = (65535 << 15) - strength2;
		int32_t sample1Pos = modFXBufferWriteIndex - ((delayTime) >> 16);

		int32_t scaledValue1L = multiply_32x32_rshift32_rounded(ring[sample1Pos & kModFXBufferIndexMask].l, strength1);
		int32_t scaledValue2L =
		    multiply_32x32_rshift32_rounded(ring[(sample1Pos - 1) & kModFXBufferIndexMask].l, strength2);
		int32_t modFXOutputL = scaledValue1L + scaledValue2L;

		if constexpr (stereo || modFXType == ModFxType::Dimension || modFXType == ModFxType::Warble) {
			delayTime = multiply_32x32_rshift32(lfo2Output, thisModFXDelayDepth) + modFXDelayOffset;
			strength2 = (delayTime & 65535) << 15;
			strength1 = (65535 << 15) - strength2;
			sample1Pos = modFXBufferWriteIndex - ((delayTime) >> 16);
		}

		int32_t scaledValue1R = multiply_32x32_rshift32_rounded(ring[sample1Pos & kModFXBufferIndexMask].r, strength1);
		int32_t scaledValue2R =
		    multiply_32x32_rshift32_rounded(ring[(sample1Pos - 1) & kModFXBufferIndexMask].r, strength2);
		int32_t modFXOutputR = scaledValue1R + scaledValue2R;

		// feedback also controls the mix? Weird but ok, I guess it makes it work on one knob
		if constexpr (modFXType == ModFxType::Flanger) {
			modFXOutputL = multiply_32x32_rshift32_rounded(modFXOutputL, feedback) << 2;
			ring[modFXBufferWriteIndex].l = add(modFXOutputL, sample.l); // Feedback
			modFXOutputR = multiply_32x32_rshift32_rounded(modFXOutputR, feedback) << 2;
			ring[modFXBufferWriteIndex].r = add(modFXOutputR, sample.r); // Feedback
		}
		else if constexpr (modFXType == ModFxType::Warble) {
			auto fback = multiply_32x32_rshift32_rounded(modFXOutputL, feedback);
			ring[modFXBufferWriteIndex].l = add(fback, sample.l); // Feedback
			fback = multiply_32x32_rshift32_rounded(modFXOutputR, feedback);
			ring[modFXBufferWriteIndex].r = add(fback, sample.r); // Feedback

			modFXOutputL <<= 1;
			modFXOutputR <<= 1;
		}
		else { // Chorus, Dimension
			modFXOutputL <<= 1;
			ring[modFXBufferWriteIndex].l = sample.l; // Feedback
			modFXOutputR <<= 1;
			ring[modFXBufferWriteIndex].r = sample.r; // Feedback
		}

		if constexpr (modFXType == ModFxType::Dimension || modFXType == ModFxType::Warble) {
			sample.l = modFXOutputL << 1;
			sample.r = modFXOutputR << 1;
		}
		else {
			sample.l = add(sample.l, modFXOutputL);
			sample.r = add(sample.r, modFXOutputR);
		}

		modFXBufferWriteIndex = (modFXBufferWriteIndex + 1) & kModFXBufferIndexMask;
		return sample;
	}

	RawFrame processOnePhaserSample(RawFrame sample, int32_t modFXDepth, int32_t feedback,
	                                int32_t lfoOutput) { // "1" is sorta represented by 1073741824 here
		int32_t _a1 = sub(
		    1073741824, multiply_32x32_rshift32_rounded(
		                    ((static_cast<uint32_t>(lfoOutput) + static_cast<uint32_t>(2147483648)) >> 1), modFXDepth));

		phaserMemory.l = add(sample.l, multiply_32x32_rshift32_rounded(phaserMemory.l, feedback) << 1);
		phaserMemory.r = add(sample.r, multiply_32x32_rshift32_rounded(phaserMemory.r, feedback) << 1);

		// Do the allpass filters
		for (auto& sample : allpassMemory) {
			RawFrame whatWasInput = phaserMemory;

			phaserMemory.l = add(multiply_32x32_rshift32_rounded(phaserMemory.l, sub(0, _a1)) << 2, sample.l);
			sample.l = add(multiply_32x32_rshift32_rounded(phaserMemory.l, _a1) << 2, whatWasInput.l);

			phaserMemory.r = add(multiply_32x32_rshift32_rounded(phaserMemory.r, sub(0, _a1)) << 2, sample.r);
			sample.r = add(multiply_32x32_rshift32_rounded(phaserMemory.r, _a1) << 2, whatWasInput.r);
		}

		sample.l = add(sample.l, phaserMemory.l);
		sample.r = add(sample.r, phaserMemory.r);

		return sample;
	}
};

} // namespace deluge::dsp::test
