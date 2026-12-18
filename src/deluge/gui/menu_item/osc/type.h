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
#include "gui/menu_item/selection.h"
#include "gui/menu_item/submenu.h"
#include "gui/ui/sound_editor.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/source.h"
#include "util/comparison.h"

#include "processing/sound/synth_mode_traits.h"
#include <hid/display/oled.h>

namespace deluge::gui {

extern gui::menu_item::Submenu dxMenu;

} // namespace deluge::gui

using deluge::gui::dxMenu;

namespace deluge::gui::menu_item::osc {
class Type final : public Selection, public FormattedTitle {
public:
	Type(l10n::String name, l10n::String title_format_str, uint8_t source_id)
	    : Selection(name), FormattedTitle(title_format_str, source_id + 1), sourceId_{source_id} {};
	void beginSession(MenuItem* navigatedBackwardFrom) override { Selection::beginSession(navigatedBackwardFrom); }

	bool mayUseDx() const { return sourceId_ == 0; }

	/// SynthMode::VIRTUAL_ANALOG offers only the waves its engine has a core for, in this order
	static constexpr std::array kAnalogTypes{OscType::SINE, OscType::SQUARE, OscType::SAW};

	static bool analog() { return synth_mode::usesAnalogOscillators(soundEditor.currentSound->synthMode); }
	/// SynthMode::SID offers the chip's waves instead (Sound::sidWaves), in their enum's order
	static bool sid() { return synth_mode::usesSidOscillators(soundEditor.currentSound->synthMode); }

	/// Which of kAnalogTypes @p type plays as (the engine's own rule: see voice_virtual_analog.cpp)
	static int32_t analogIndex(OscType type) {
		switch (type) {
		case OscType::SINE:
			return 0;
		case OscType::SQUARE:
		case OscType::ANALOG_SQUARE:
			return 1;
		default:
			return 2;
		}
	}

	void readCurrentValue() override {
		if (sid()) {
			setValue(soundEditor.currentSound->sidWaves[sourceId_]);
			return;
		}
		if (analog()) {
			setValue(analogIndex(soundEditor.currentSound->sources[sourceId_].oscType));
			return;
		}
		int32_t rawVal = static_cast<int32_t>(soundEditor.currentSound->sources[sourceId_].oscType);
		if (!mayUseDx() && rawVal > static_cast<int32_t>(OscType::DX7)) {
			rawVal -= 1;
		}
		setValue(rawVal);
	}
	void writeCurrentValue() override {
		if (sid()) {
			soundEditor.currentSound->sidWaves[sourceId_] = getValue<SidWave>();
			return;
		}
		OscType oldValue = soundEditor.currentSound->sources[sourceId_].oscType;
		auto newValue =
		    analog() ? kAnalogTypes[std::clamp<int32_t>(getValue(), 0, kAnalogTypes.size() - 1)] : getValue<OscType>();
		if (!analog() && !mayUseDx() && static_cast<int32_t>(newValue) >= static_cast<int32_t>(OscType::DX7)) {
			newValue = static_cast<OscType>(static_cast<int32_t>(newValue) + 1);
		}

		const auto needs_unassignment = {
		    OscType::INPUT_L,
		    OscType::INPUT_R,
		    OscType::INPUT_STEREO,
		    OscType::SAMPLE,
		    OscType::DX7,

		    // Haven't actually really determined if this needs to be here - maybe not?
		    OscType::WAVETABLE,
		};

		if (util::one_of(oldValue, needs_unassignment) || util::one_of(newValue, needs_unassignment)) {
			soundEditor.currentSound->killAllVoices();
		}

		soundEditor.currentSound->sources[sourceId_].setOscType(newValue);

		if (oldValue == OscType::SQUARE || newValue == OscType::SQUARE) {
			soundEditor.currentSound->setupPatchingForAllParamManagers(currentSong);
		}
	}

	[[nodiscard]] std::string_view getTitle() const override { return FormattedTitle::title(); }

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		using enum l10n::String;
		if (sid()) {
			static_assert(kNumSidWaves == 8, "an option per SidWave, in its order");
			return {l10n::getView(STRING_FOR_TRIANGLE),     l10n::getView(STRING_FOR_SAW),
			        l10n::getView(STRING_FOR_PULSE),        l10n::getView(STRING_FOR_NOISE),
			        l10n::getView(STRING_FOR_SAW_TRIANGLE), l10n::getView(STRING_FOR_PULSE_TRIANGLE),
			        l10n::getView(STRING_FOR_PULSE_SAW),    l10n::getView(STRING_FOR_PULSE_SAW_TRIANGLE)};
		}
		if (analog()) {
			return {l10n::getView(STRING_FOR_SINE), l10n::getView(STRING_FOR_SQUARE), l10n::getView(STRING_FOR_SAW)};
		}
		deluge::vector options = {
		    l10n::getView(STRING_FOR_SINE),          //<
		    l10n::getView(STRING_FOR_TRIANGLE),      //<
		    l10n::getView(STRING_FOR_SQUARE),        //<
		    l10n::getView(STRING_FOR_ANALOG_SQUARE), //<
		    l10n::getView(STRING_FOR_SAW),           //<
		    l10n::getView(STRING_FOR_ANALOG_SAW),    //<
		    l10n::getView(STRING_FOR_SUPERSAW),      //<
		    l10n::getView(STRING_FOR_WAVETABLE),     //<
		};

		if (synth_mode::limitsToRingmoddableOscTypes(soundEditor.currentSound->synthMode)) {
			return options;
		}

		options.emplace_back(l10n::getView(STRING_FOR_SAMPLE));

		if (mayUseDx()) {
			options.emplace_back(l10n::getView(STRING_FOR_DX7));
		}

		if (AudioEngine::micPluggedIn || AudioEngine::lineInPluggedIn) {
			options.emplace_back(l10n::getView(STRING_FOR_INPUT_LEFT));
			options.emplace_back(l10n::getView(STRING_FOR_INPUT_RIGHT));
			options.emplace_back(l10n::getView(STRING_FOR_INPUT_STEREO));
		}
		else {
			options.emplace_back(l10n::getView(STRING_FOR_INPUT));
		}

		return options;
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		return synth_mode::oscTypeApplies(sound->synthMode);
	}

	MenuItem* selectButtonPress() override {
		if (sid() || soundEditor.currentSound->sources[sourceId_].oscType != OscType::DX7) {
			return nullptr;
		}
		return &dxMenu;
	}

	[[nodiscard]] bool showColumnLabel() const override { return false; }

	void renderInHorizontalMenu(const SlotPosition& slot) override {
		oled_canvas::Canvas& image = OLED::main;

		// A SID wave with an icon of its own is drawn as it, the rest by name
		if (sid()) {
			const SidWave wave = soundEditor.currentSound->sidWaves[sourceId_];
			const Icon* icon = wave == SidWave::TRIANGLE ? &OLED::triangleIcon
			                   : wave == SidWave::SAW    ? &OLED::sawIcon
			                   : wave == SidWave::PULSE  ? &OLED::squareIcon
			                                             : nullptr;
			if (icon != nullptr) {
				image.drawIconCentered(*icon, slot.start_x, slot.width, slot.start_y + kHorizontalMenuSlotYOffset + 2);
				return;
			}
			// A slot fits about four letters
			static constexpr std::array<char const*, kNumSidWaves> kShortNames{"TRI", "SAW", "PUL", "NOIS",
			                                                                   "S+T", "P+T", "P+S", "PST"};
			return image.drawStringCentered(kShortNames[static_cast<size_t>(wave)], slot.start_x,
			                                slot.start_y + kHorizontalMenuSlotYOffset + 5, kTextTitleSpacingX,
			                                kTextTitleSizeY, slot.width);
		}

		const OscType osc_type = soundEditor.currentSound->sources[sourceId_].oscType;
		if (osc_type == OscType::DX7) {
			const auto option = getOptions(OptType::FULL)[getValue()].data();
			return image.drawStringCentered(option, slot.start_x, slot.start_y + kHorizontalMenuSlotYOffset + 5,
			                                kTextTitleSpacingX, kTextTitleSizeY, slot.width);
		}

		const Icon& icon = [&] {
			switch (osc_type) {
			case OscType::SINE:
				return OLED::sineIcon;
			case OscType::TRIANGLE:
				return OLED::triangleIcon;
			case OscType::SQUARE:
			case OscType::ANALOG_SQUARE:
				return OLED::squareIcon;
			case OscType::SAW:
			case OscType::ANALOG_SAW_2:
			case OscType::SUPERSAW:
				return OLED::sawIcon;
			case OscType::SAMPLE:
				return OLED::sampleIcon;
			case OscType::INPUT_STEREO:
			case OscType::INPUT_L:
			case OscType::INPUT_R:
				return AudioEngine::lineInPluggedIn ? OLED::inputIcon : OLED::micIcon;
			case OscType::WAVETABLE:
				return OLED::wavetableIcon;
			default:
				return OLED::sineIcon;
			}
		}();

		image.drawIconCentered(icon, slot.start_x, slot.width, slot.start_y + kHorizontalMenuSlotYOffset + 2);

		if (osc_type == OscType::ANALOG_SQUARE || osc_type == OscType::ANALOG_SAW_2 || osc_type == OscType::SUPERSAW) {
			const int32_t x = slot.start_x + 4;
			constexpr int32_t y = OLED_MAIN_HEIGHT_PIXELS - kTextSpacingY - 8;
			image.clearAreaExact(x - 1, y - 1, x + kTextSpacingX + 1, y + kTextSpacingY + 1);
			image.drawChar(osc_type == OscType::SUPERSAW ? 'S' : 'A', x, y, kTextSpacingX, kTextSpacingY);
		}
	}

	bool wrapAround() override {
		return parent != nullptr && parent->renderingStyle() == Submenu::RenderingStyle::HORIZONTAL;
	}

private:
	uint8_t sourceId_;
};

} // namespace deluge::gui::menu_item::osc
