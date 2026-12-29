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
#include "definitions_cxx.hpp"
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/paired_sound.h"
#include "gui/menu_item/source/patched_param.h"
#include "modulation/params/param_set.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::osc {
/// In SynthMode::VIRTUAL_ANALOG and PHYSICAL this is the source's timbre: an oscillator's or an exciter's. It's
/// bipolar like a pan, 0 in the middle, which is where a pulse width of 0 lands. A virtual analog oscillator plays its
/// plain wave at 0
class PulseWidth final : public source::PatchedParam, public FormattedTitle {
public:
	PulseWidth(l10n::String name, l10n::String title_format_str, int32_t newP, uint8_t source_id)
	    : PatchedParam(name, newP, source_id), FormattedTitle(title_format_str, source_id + 1),
	      paired_title_(l10n::String::STRING_FOR_OSC_TIMBRE_MENU_TITLE, source_id + 1) {}

	[[nodiscard]] std::string_view getName() const override {
		return editingPairedSound() ? l10n::getView(l10n::String::STRING_FOR_TIMBRE) : PatchedParam::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		return editingPairedSound() ? paired_title_.title() : FormattedTitle::title();
	}

	int32_t getFinalValue() override {
		return editingPairedSound() ? computeFinalValueForPan(this->getValue())
		                            : computeFinalValueForHalfPrecisionMenuItem(this->getValue());
	}

	void readCurrentValue() override {
		const int32_t value = getControlValue();
		this->setValue(editingPairedSound() ? computeCurrentValueForPan(value)
		                                    : computeCurrentValueForHalfPrecisionMenuItem(value));
	}

	[[nodiscard]] int32_t getMinValue() const override {
		return editingPairedSound() ? kMinMenuRelativeValue : PatchedParam::getMinValue();
	}
	[[nodiscard]] int32_t getMaxValue() const override {
		return editingPairedSound() ? kMaxMenuRelativeValue : PatchedParam::getMaxValue();
	}
	[[nodiscard]] RenderingStyle getRenderingStyle() const override {
		return editingPairedSound() ? PAN : PatchedParam::getRenderingStyle();
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		const auto sound = static_cast<Sound*>(modControllable);
		if (synth_mode::usesKeosModels(sound->synthMode)) {
			return false; // Keos morphs its own wavetable shape; pulse width does nothing here
		}
		if (!synth_mode::oscTypeApplies(sound->synthMode)) {
			return false;
		}

		const OscType oscType = sound->sources[source_id_].oscType;
		if (synth_mode::usesPhysicalModels(sound->synthMode)) {
			return true; // every exciter's hardness or density (voice_physical.cpp)
		}
		if (synth_mode::usesAnalogOscillators(sound->synthMode)) {
			return oscType != OscType::SINE; // the sine has no timbre (voice_virtual_analog.cpp)
		}
		if (oscType == OscType::WAVETABLE) {
			auto& source = sound->sources[source_id_];
			return source.hasAtLeastOneAudioFileLoaded();
		}

		return oscType != OscType::SAMPLE && oscType != OscType::INPUT_L && oscType != OscType::INPUT_R
		       && oscType != OscType::INPUT_STEREO;
	}

	void renderInHorizontalMenu(const SlotPosition& slot) override {
		if (editingPairedSound()) { // a timbre, not a pulse: drawn as the bipolar value it is
			PatchedParam::renderInHorizontalMenu(slot);
			return;
		}
		oled_canvas::Canvas& image = OLED::main;

		const float norm = getValue() / 50.0f;

		constexpr int32_t x_padding = 4;
		const uint8_t width = slot.width - x_padding * 2;

		int32_t start_x = slot.start_x + x_padding;
		int32_t end_x = start_x + width - 1;
		int32_t start_y = slot.start_y + kHorizontalMenuSlotYOffset;
		int32_t end_y = slot.start_y + slot.height - 6;

		int32_t pw_min_x = start_x + 2;
		int32_t pw_max_x = start_x + width / 2;
		int32_t pw_width = pw_max_x - pw_min_x;
		int32_t pw_x = pw_max_x - pw_width * norm;

		image.drawVerticalLine(start_x, start_y, end_y);
		image.drawHorizontalLine(start_y, start_x, pw_x);
		image.drawVerticalLine(pw_x, start_y, end_y);
		image.drawHorizontalLine(end_y, pw_x, end_x);
	}

private:
	FormattedTitle paired_title_;
};

} // namespace deluge::gui::menu_item::osc
