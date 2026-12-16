/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "modulation/automation/auto_param.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/patch/polarity.h"
#include "util/fixedpoint.h"
#include <algorithm>
#include <cstdint>

class Sound;
class ParamManagerForTimeline;
class InstrumentClip;

class PatchCable {
public:
	PatchCable() { param.rebindClipValueAfterMove(&clipValue); }
	// Layering a clip adjustment over a changed baseline can exceed the strength range
	// which patching assumes. Clamp what rendering sees; the stored layers stay intact.
	[[nodiscard]] [[gnu::noinline]] int32_t getValue() const {
		return std::clamp(param.getValueForRender(), -kMaxStrength, kMaxStrength);
	}
	static constexpr int32_t kMaxStrength = 1073741824;
	void setDefaultPolarity();
	static bool hasPolarity(PatchSource source);
	static Polarity getDefaultPolarity(PatchSource source);
	void setup(PatchSource newFrom, uint8_t newTo, int32_t newAmount);
	bool isActive();
	void initAmount(int32_t value);
	void makeUnusable();
	/// @brief Converts a patch cable source to the correct polarity.
	/// The source is required because some sources are stored unipolar
	int32_t toPolarity(int32_t value) {
		// aftertouch is stored unipolar, all others are stored bipolar
		if (from == PatchSource::AFTERTOUCH) {
			if (polarity != Polarity::BIPOLAR) {
				return value;
			}
			return (value - (std::numeric_limits<int32_t>::max() / 2)) * 2; // Convert from unipolar to bipolar
		}
		// Because unipolar mod wheel and bipolar MPE y share the same mod source we can't convert :(
		if (from == PatchSource::Y || polarity == Polarity::BIPOLAR) {
			return value;
		}
		return (value / 2) + (std::numeric_limits<int32_t>::max() / 2); // Convert from bipolar to unipolar
	}
	/// Whether this cable adds a fraction of its destination's whole range (see modulation/patch/unipolar_cable.h)
	/// rather than combining like a bipolar cable. X and Y ignore polarity.
	[[gnu::always_inline]] [[nodiscard]] bool isAdditiveUnipolar() const {
		return polarity == Polarity::UNIPOLAR && from != PatchSource::X && from != PatchSource::Y;
	}
	[[gnu::always_inline]] [[nodiscard]] int32_t applyRangeAdjustment(int32_t value) const {
		int32_t small = multiply_32x32_rshift32(value, *this->rangeAdjustmentPointer);
		return signed_saturate<32 - 5>(small) << 3; // Not sure if these limits are as wide as they could be...
	}

	PatchSource from{PatchSource::NONE};
	Polarity polarity{Polarity::BIPOLAR};
	ParamDescriptor destinationParamDescriptor;
	ClipParamValue clipValue;
	AutoParam param; // Amounts have to be within +1073741824 and -1073741824
	int32_t const* rangeAdjustmentPointer = nullptr;
};
