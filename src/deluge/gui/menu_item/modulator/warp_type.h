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
#pragma once
#include "gui/l10n/l10n.h"
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/paired_sound.h"
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/synth_mode_traits.h"
#include <algorithm>

namespace deluge::gui::menu_item::modulator {

/// SynthMode::VIRTUAL_ANALOG: what a modulator's warper does (AnalogWarpType), options in its enum order.
/// SynthMode::PHYSICAL: its resonator, options in kPhysicalWarpTypes's order
class WarpType final : public Selection, public FormattedTitle {
public:
	WarpType(l10n::String name, l10n::String title_format_str, uint8_t modulator)
	    : Selection(name), FormattedTitle(title_format_str, modulator + 1), modulator_{modulator} {}

	[[nodiscard]] std::string_view getTitle() const override { return FormattedTitle::title(); }

	void readCurrentValue() override {
		const AnalogWarpType type = soundEditor.currentSound->analogWarpTypes[modulator_];
		if (editingPhysicalSound()) {
			const auto* found = std::ranges::find(kPhysicalWarpTypes, type);
			this->setValue(found != kPhysicalWarpTypes.end() ? found - kPhysicalWarpTypes.begin() : 0);
			return;
		}
		// The physical mode's types are off here
		this->setValue(util::to_underlying(type) < kNumAnalogWarpTypes ? util::to_underlying(type) : 0);
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		const bool physical = editingPhysicalSound();
		const auto type =
		    physical ? kPhysicalWarpTypes[std::clamp<int32_t>(this->getValue(), 0, kPhysicalWarpTypes.size() - 1)]
		             : this->getValue<AnalogWarpType>();
		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			for (Drum* drum = getCurrentKit()->firstDrum; drum != nullptr; drum = drum->next) {
				if (drum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(drum);
					// Only those of the same mode: the types are the mode's
					if (synth_mode::usesPhysicalModels(soundDrum->synthMode) == physical
					    && synth_mode::hasPairedSources(soundDrum->synthMode)) {
						soundDrum->setAnalogWarpType(modulator_, type, currentSong);
					}
				}
			}
		}
		else {
			soundEditor.currentSound->setAnalogWarpType(modulator_, type, currentSong);
		}
	}

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		using enum l10n::String;
		if (editingPhysicalSound()) {
			static_assert(kPhysicalWarpTypes.size() == 5, "an option per kPhysicalWarpTypes, in its order");
			return {l10n::getView(STRING_FOR_OFF), l10n::getView(STRING_FOR_STRING), l10n::getView(STRING_FOR_BAR),
			        l10n::getView(STRING_FOR_BELL), l10n::getView(STRING_FOR_DRUM)};
		}
		static_assert(kNumAnalogWarpTypes == 5, "an option per virtual analog AnalogWarpType, in its order");
		return {l10n::getView(STRING_FOR_OFF), l10n::getView(STRING_FOR_FM), l10n::getView(STRING_FOR_SYNC),
		        l10n::getView(STRING_FOR_RINGMOD), l10n::getView(STRING_FOR_PHASE_DISTORTION)};
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		return synth_mode::hasPairedSources(sound->synthMode);
	}

private:
	uint8_t modulator_;
};

} // namespace deluge::gui::menu_item::modulator
