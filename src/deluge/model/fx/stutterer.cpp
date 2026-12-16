/*
 * Copyright © 2016-2024 Synthstrom Audible Limited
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

#include "model/fx/stutterer.h"
#include "dsp/stereo_sample.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"

namespace params = deluge::modulation::params;

Stutterer stutterer{};

void Stutterer::initParams(ParamManager* paramManager) {
	paramManager->getUnpatchedParamSet()->params[params::UNPATCHED_STUTTER_RATE].setCurrentValueBasicForSetup(0);
}

int32_t Stutterer::getStutterRate(ParamManager* paramManager, int32_t magnitude, uint32_t timePerTickInverse) {
	UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
	int32_t param_value = paramManager->getUnpatchedValueForRender(params::UNPATCHED_STUTTER_RATE);

	// Quantized Stutter diff
	// Convert to knobPos (range -64 to 64) for easy operation
	int32_t knob_pos = unpatchedParams->paramValueToKnobPos(param_value, nullptr);
	// Add diff "lastQuantizedKnobDiff" (this value will be set if Quantized Stutter is On, zero if not so this will be
	// a no-op)
	knob_pos = knob_pos + lastQuantizedKnobDiff;
	// Avoid the param to go beyond limits
	if (knob_pos < -64) {
		knob_pos = -64;
	}
	else if (knob_pos > 64) {
		knob_pos = 64;
	}
	// Convert back to value range
	param_value = unpatchedParams->knobPosToParamValue(knob_pos, nullptr);

	int32_t rate =
	    getFinalParameterValueExp(paramNeutralValues[params::GLOBAL_DELAY_RATE], cableToExpParamShortcut(param_value));

	if (sync != 0) {
		rate = multiply_32x32_rshift32(rate, timePerTickInverse);

		// Limit to the biggest number we can store...
		int32_t lShiftAmount = sync + 6 - magnitude;
		int32_t limit = 2147483647 >> lShiftAmount;
		rate = std::min(rate, limit);
		rate <<= lShiftAmount;
	}
	return rate;
}

Error Stutterer::beginStutter(void* source, ParamManagerForTimeline* paramManager, StutterConfig sc, int32_t magnitude,
                              uint32_t timePerTickInverse) {
	stutterConfig = sc;
	currentReverse = stutterConfig.reversed;
	if (stutterConfig.quantized) {
		UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();
		int32_t param_value = paramManager->getUnpatchedValueForRender(params::UNPATCHED_STUTTER_RATE);
		int32_t knob_pos = unpatchedParams->paramValueToKnobPos(param_value, nullptr);
		if (knob_pos < -39) {
			knob_pos = -16; // 4ths
		}
		else if (knob_pos < -14) {
			knob_pos = -8; // 8ths
		}
		else if (knob_pos < 14) {
			knob_pos = 0; // 16ths
		}
		else if (knob_pos < 39) {
			knob_pos = 8; // 32nds
		}
		else {
			knob_pos = 16; // 64ths
		}
		// Save the clip value, including any part hidden by saturation, to restore afterwards. The render
		// value only chooses the division.
		ClipParamValue* clip = unpatchedParams->getClipValueStorage(params::UNPATCHED_STUTTER_RATE);
		clip_value_before_stuttering_ = (clip != nullptr) ? clip->getUnclampedValue() : param_value;
		lastQuantizedKnobDiff = knob_pos;

		// When stuttering, we center the value at 0, so the center is the reference for the stutter rate that we
		// selected just before pressing the knob and we use the lastQuantizedKnobDiff value to calculate the relative
		// (real) value
		unpatchedParams->params[params::UNPATCHED_STUTTER_RATE].setCurrentValueBasicForSetup(0);
	}

	// You'd think I should apply "false" here, to make it not add extra space to the buffer, but somehow this seems to
	// sound as good if not better (in terms of ticking / crackling)...
	Error error = buffer.init(getStutterRate(paramManager, magnitude, timePerTickInverse), 0, true);
	if (error == Error::NONE) {
		status = Status::RECORDING;
		sizeLeftUntilRecordFinished = buffer.size();
		stutterSource = source;
	}
	return error;
}
void Stutterer::processStutter(std::span<StereoSample> audio, ParamManager* paramManager, int32_t magnitude,
                               uint32_t timePerTickInverse) {
	int32_t rate = getStutterRate(paramManager, magnitude, timePerTickInverse);

	buffer.setupForRender(rate);

	if (status == Status::RECORDING) {
		for (StereoSample sample : audio) {
			int32_t strength1;
			int32_t strength2;

			if (buffer.isNative()) {
				buffer.clearAndMoveOn();
				sizeLeftUntilRecordFinished--;
			}
			else {
				strength2 = buffer.advance([&] {
					buffer.clearAndMoveOn();
					sizeLeftUntilRecordFinished--;
				});
				strength1 = 65536 - strength2;
			}

			buffer.write(sample, strength1, strength2);
		}

		if (sizeLeftUntilRecordFinished < 0) {
			if (currentReverse) {
				buffer.setCurrent(buffer.end() - 1);
			}
			else {
				buffer.setCurrent(buffer.begin());
			}
			status = Status::PLAYING;
		}
	}
	else { // PLAYING
		for (StereoSample& sample : audio) {
			int32_t strength1;
			int32_t strength2;

			if (buffer.isNative()) {
				if (currentReverse) {
					buffer.moveBack(); // move backward in the buffer
				}
				else {
					buffer.moveOn(); // move forward in the buffer
				}
				sample.l = buffer.current().l;
				sample.r = buffer.current().r;
			}
			else {
				if (currentReverse) {
					strength2 = buffer.retreat([&] { buffer.moveBack(); });
				}
				else {
					strength2 = buffer.advance([&] { buffer.moveOn(); });
				}

				strength1 = 65536 - strength2;

				// Both cursor directions return a fraction toward the next sample.
				StereoSample* nextPos = &buffer.current() + 1;
				if (nextPos == buffer.end()) {
					nextPos = buffer.begin();
				}
				StereoSample& fromDelay1 = buffer.current();
				StereoSample& fromDelay2 = *nextPos;
				sample.l = (multiply_32x32_rshift32(fromDelay1.l, strength1 << 14)
				            + multiply_32x32_rshift32(fromDelay2.l, strength2 << 14))
				           << 2;
				sample.r = (multiply_32x32_rshift32(fromDelay1.r, strength1 << 14)
				            + multiply_32x32_rshift32(fromDelay2.r, strength2 << 14))
				           << 2;
			}

			// If ping-pong is active and we're at the start or end of the buffer, reverse the direction
			if (stutterConfig.pingPong
			    && ((currentReverse && &buffer.current() == buffer.begin())
			        || (!currentReverse && &buffer.current() == buffer.end() - 1))) {
				currentReverse = !currentReverse;
			}
		}
	}
}

// paramManager is optional - if you don't send it, it won't change the stutter rate
void Stutterer::endStutter(ParamManagerForTimeline* paramManager) {
	buffer.discard();
	status = Status::OFF;

	bool automationOccurred = false;

	if (paramManager) {

		UnpatchedParamSet* unpatchedParams = paramManager->getUnpatchedParamSet();

		if (stutterConfig.quantized) {
			// Sset back the value it had just before stuttering so orange LEDs are redrawn.
			ClipParamValue* clip = unpatchedParams->getClipValueStorage(params::UNPATCHED_STUTTER_RATE);
			if (clip != nullptr) {
				clip->setUnclampedValue(clip_value_before_stuttering_);
			}
			else {
				unpatchedParams->params[params::UNPATCHED_STUTTER_RATE].setCurrentValueBasicForSetup(
				    ClipParamValue::resolve(clip_value_before_stuttering_));
			}
		}
		else {
			// Regular Stutter FX (if below middle value, reset it back to middle)
			// Normally we shouldn't call this directly, but it's ok because automation isn't allowed for stutter anyway
			if (paramManager->getUnpatchedValueForRender(params::UNPATCHED_STUTTER_RATE) < 0) {
				unpatchedParams->params[params::UNPATCHED_STUTTER_RATE].setCurrentValueBasicForSetup(0);
			}
		}
	}
	// Reset temporary and diff values for Quantized stutter
	lastQuantizedKnobDiff = 0;
	clip_value_before_stuttering_ = 0;
	stutterSource = nullptr;
}
