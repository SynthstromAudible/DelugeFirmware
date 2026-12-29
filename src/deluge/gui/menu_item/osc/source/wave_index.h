/*
 * Copyright (c) 2014-2023 Synthstrom Audible Limited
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
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/paired_sound.h"
#include "gui/menu_item/source/patched_param.h"
#include "gui/menu_item/value_scaling.h"
#include "modulation/params/param_set.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"
#include <algorithm>

namespace deluge::gui::menu_item::osc::source {
/// In SynthMode::VIRTUAL_ANALOG and PHYSICAL this is the source's colour: an oscillator's or an exciter's. An
/// exciter's and a virtual analog square's are bipolar like a pan (as osc::PulseWidth's timbre), 0 in the middle, which
/// is where a wave index of 0 lands. A virtual analog sine's goes one way
/// (analogColourIsOneWay()): 0 to 50 over the param's upper half, as a pulse width's menu outside these modes, so a
/// wave index of 0 is its 0, the plain sine, and anything below that (left from the square's negative side, say) shows
/// as 0, which is how it sounds
class WaveIndex final : public menu_item::source::PatchedParam, public FormattedTitle {
public:
	WaveIndex(l10n::String name, l10n::String title_format_str, int32_t newP, uint8_t source_id)
	    : PatchedParam(name, newP, source_id), FormattedTitle(title_format_str, source_id + 1),
	      paired_title_(l10n::String::STRING_FOR_OSC_COLOUR_MENU_TITLE, source_id + 1) {}

	[[nodiscard]] std::string_view getName() const override {
		return editingPairedSound() ? l10n::getView(l10n::String::STRING_FOR_COLOUR) : PatchedParam::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		return editingPairedSound() ? paired_title_.title() : FormattedTitle::title();
	}

	int32_t getFinalValue() override {
		if (oneWay()) {
			return computeFinalValueForHalfPrecisionMenuItem(this->getValue());
		}
		return editingPairedSound() ? computeFinalValueForPan(this->getValue()) : PatchedParam::getFinalValue();
	}

	void readCurrentValue() override {
		if (!editingPairedSound()) {
			PatchedParam::readCurrentValue();
			return;
		}
		const int32_t value = getControlValue();
		this->setValue(oneWay() ? std::max<int32_t>(computeCurrentValueForHalfPrecisionMenuItem(value), 0)
		                        : computeCurrentValueForPan(value));
	}

	[[nodiscard]] int32_t getMinValue() const override {
		if (oneWay()) {
			return 0;
		}
		return editingPairedSound() ? kMinMenuRelativeValue : PatchedParam::getMinValue();
	}
	[[nodiscard]] int32_t getMaxValue() const override {
		if (oneWay()) {
			return kMaxMenuValue;
		}
		return editingPairedSound() ? kMaxMenuRelativeValue : PatchedParam::getMaxValue();
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		const auto sound = static_cast<Sound*>(modControllable);
		if (synth_mode::usesKeosModels(sound->synthMode)) {
			return false; // Keos morphs its own wavetable shape; the wave index does nothing here
		}
		auto& source = sound->sources[source_id_];
		if (!synth_mode::oscTypeApplies(sound->synthMode)) {
			return false;
		}
		if (synth_mode::usesPhysicalModels(sound->synthMode)) {
			// A pluck's and noise's brightness; a strike has none (physical_exciter_mapping.h)
			return source.oscType != OscType::SINE;
		}
		if (synth_mode::usesAnalogOscillators(sound->synthMode)) {
			// The sine and square take a colour, the saw doesn't (voice_virtual_analog.cpp's modelFor())
			return source.oscType == OscType::SINE || source.oscType == OscType::SQUARE
			       || source.oscType == OscType::ANALOG_SQUARE;
		}
		// The supersaw uses it for spread
		return source.oscType == OscType::SUPERSAW
		       || (source.oscType == OscType::WAVETABLE && source.hasAtLeastOneAudioFileLoaded());
	}

	[[nodiscard]] RenderingStyle getRenderingStyle() const override {
		return editingPairedSound() && !oneWay() ? PAN : SLIDER;
	}

private:
	/// Whether it's a virtual analog sine's colour, which goes one way. Asked each time rather than kept: the
	/// oscillator's type can change between one reading of the menu and the next
	[[nodiscard]] bool oneWay() const {
		const Sound* sound = soundEditor.currentSound;
		return sound != nullptr && analogColourIsOneWay(sound->synthMode, sound->sources[source_id_].oscType);
	}

	FormattedTitle paired_title_;
};
} // namespace deluge::gui::menu_item::osc::source
