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

/// Where a cable finds its depth among the patcher's range values: the first is the neutral depth of a cable nothing
/// controls, the rest belong to the range Destinations being patched, in order.
constexpr uint8_t kNeutralRangeSlot = 0;

/// A cable's polarity. Rendering keeps routes worked out from it, so writing it marks those out of date.
class CablePolarity {
public:
	CablePolarity() = default;
	CablePolarity(const CablePolarity&) = default;
	~CablePolarity() = default;
	CablePolarity& operator=(const CablePolarity& other) { return *this = other.value_; }
	CablePolarity& operator=(Polarity polarity) {
		value_ = polarity;
		parameterValuesChanged();
		return *this;
	}
	operator Polarity() const { return value_; }

private:
	Polarity value_{Polarity::BIPOLAR};
};

/// How a cable's source value becomes what its strength multiplies.
enum class SourceForm : uint8_t {
	AS_STORED,
	BIPOLAR_TO_UNIPOLAR,
	AFTERTOUCH_TO_BIPOLAR,
	AFTERTOUCH_TO_RANGE,
};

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
	/// How to convert this cable's source value to its polarity.
	/// Aftertouch is stored unipolar, all others are stored bipolar.
	[[nodiscard]] SourceForm sourceForm() const {
		if (from == PatchSource::AFTERTOUCH) {
			if (!destinationParamDescriptor.isJustAParam()) {
				return SourceForm::AFTERTOUCH_TO_RANGE;
			}
			return (polarity == Polarity::BIPOLAR) ? SourceForm::AFTERTOUCH_TO_BIPOLAR : SourceForm::AS_STORED;
		}
		// Because unipolar mod wheel and bipolar MPE y share the same mod source we can't convert :(
		if (from == PatchSource::Y || polarity == Polarity::BIPOLAR) {
			return SourceForm::AS_STORED;
		}
		return SourceForm::BIPOLAR_TO_UNIPOLAR;
	}
	/// Whether this cable adds a fraction of its destination's whole range (see modulation/patch/unipolar_cable.h)
	/// rather than combining like a bipolar cable. X and Y ignore polarity.
	[[gnu::always_inline]] [[nodiscard]] bool isAdditiveUnipolar() const {
		return polarity == Polarity::UNIPOLAR && from != PatchSource::X && from != PatchSource::Y;
	}

	PatchSource from{PatchSource::NONE};
	CablePolarity polarity;
	uint8_t rangeSlot = kNeutralRangeSlot;
	ParamDescriptor destinationParamDescriptor;
	ClipParamValue clipValue;
	AutoParam param; // Amounts have to be within +1073741824 and -1073741824
};
