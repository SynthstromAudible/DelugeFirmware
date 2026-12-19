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
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/view.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_template.h"
#include <array>

namespace deluge::gui::menu_item {
class SynthModeSelection final : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override { this->setValue(soundEditor.currentSound->synthMode); }
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		auto current_value = this->getValue<::SynthMode>();

		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

			Kit* kit = getCurrentKit();
			InstrumentClip* clip = getCurrentInstrumentClip();

			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				// Note: we need to apply the same filtering as stated in the isRelevant() function
				if (thisDrum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
					// Note: we need to apply the same filtering as stated in the isRelevant() function
					if (soundDrum->sources[0].oscType <= kLastRingmoddableOscType
					    && soundDrum->sources[1].oscType <= kLastRingmoddableOscType) {
						// Only this clip's rows have parameters to set up; drums with rows in other clips just switch
						if (clip != nullptr && clip->getNoteRowForDrum(soundDrum) != nullptr) {
							std::array<char, MODEL_STACK_MAX_SIZE> modelStackMemory{};
							setMode(*soundDrum, current_value,
							        getModelStackFromSoundDrum(modelStackMemory.data(), soundDrum));
						}
						else {
							soundDrum->setSynthMode(current_value, currentSong);
						}
					}
				}
			}
		}
		// Or, the normal case of just one sound
		else {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			setMode(*soundEditor.currentSound, current_value, soundEditor.getCurrentModelStack(modelStackMemory));
		}
		view.setKnobIndicatorLevels();
	}

	/// Switches the sound to mode. Switching to SID from another mode applies the SID Chip template, a classic chip
	/// sound, as the oscillators would otherwise keep settings made for the other mode. If the template can't apply
	/// (it shows why), the sound switches without it.
	static void setMode(Sound& sound, ::SynthMode mode, ModelStackWithThreeMainThings* modelStack) {
		if (mode == ::SynthMode::SID && sound.synthMode != ::SynthMode::SID
		    && sound.applyTemplate(SoundTemplate::SID_CHIP, modelStack)) {
			return;
		}
		sound.setSynthMode(mode, currentSong);
	}

	/// One name per SynthMode, in enum order (the option index is the enum value)
	static constexpr std::array kOptionNames{
	    l10n::String::STRING_FOR_SUBTRACTIVE,    // SynthMode::SUBTRACTIVE
	    l10n::String::STRING_FOR_FM,             // SynthMode::FM
	    l10n::String::STRING_FOR_RINGMOD,        // SynthMode::RINGMOD
	    l10n::String::STRING_FOR_VIRTUAL_ANALOG, // SynthMode::VIRTUAL_ANALOG
	    l10n::String::STRING_FOR_SID,            // SynthMode::SID
	};
	static_assert(kOptionNames.size() == kNumSynthModes);

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		deluge::vector<std::string_view> options;
		for (l10n::String name : kOptionNames) {
			options.push_back(l10n::getView(name));
		}
		return options;
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		return (sound->sources[0].oscType <= kLastRingmoddableOscType
		        && sound->sources[1].oscType <= kLastRingmoddableOscType);
	}
};
} // namespace deluge::gui::menu_item
