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
#include "hid/display/display.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include <array>

namespace deluge::gui::menu_item {
class SynthModeSelection final : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override { this->setValue(soundEditor.currentSound->synthMode); }
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		auto current_value = this->getValue<::SynthMode>();
		// A sound switched into the physical mode gets the cables and params it wants there (Sound's
		// setupPhysicalPatching()): in this clip, its params and cables being the clip's own, and, with Track Link, in
		// every clip sharing the sound. Each drum of a kit gets its cables all or none, by itself. The mode switches
		// either way; where cables didn't fit, the first reason shows, once
		Error error = Error::NONE;
		const auto entering = [current_value](const Sound& sound) {
			return current_value == ::SynthMode::PHYSICAL && sound.synthMode != ::SynthMode::PHYSICAL;
		};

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
						const bool patch = entering(*soundDrum);
						soundDrum->setSynthMode(current_value, currentSong);
						// (A drum with no row in this clip has no params here)
						if (patch && clip->getNoteRowForDrum(soundDrum) != nullptr) {
							char modelStackMemory[MODEL_STACK_MAX_SIZE];
							const Error drum_error = soundDrum->setupPhysicalPatching(
							    getModelStackFromSoundDrum(modelStackMemory, soundDrum));
							if (error == Error::NONE) {
								error = drum_error;
							}
						}
					}
				}
			}
		}
		// Or, the normal case of just one sound
		else {
			const bool patch = entering(*soundEditor.currentSound);
			soundEditor.currentSound->setSynthMode(current_value, currentSong);
			if (patch) {
				char modelStackMemory[MODEL_STACK_MAX_SIZE];
				error =
				    soundEditor.currentSound->setupPhysicalPatching(soundEditor.getCurrentModelStack(modelStackMemory));
			}
		}
		cables_refused_ = error != Error::NONE;
		if (cables_refused_) {
			display->displayError(error);
		}
		view.setKnobIndicatorLevels();
	}
	// So a horizontal menu leaves the error showing, not the mode's name
	[[nodiscard]] bool lastEditRefused() const override { return cables_refused_; }

	/// One name per SynthMode, in enum order (the option index is the enum value)
	static constexpr std::array kOptionNames{
	    l10n::String::STRING_FOR_SUBTRACTIVE,    // SynthMode::SUBTRACTIVE
	    l10n::String::STRING_FOR_FM,             // SynthMode::FM
	    l10n::String::STRING_FOR_RINGMOD,        // SynthMode::RINGMOD
	    l10n::String::STRING_FOR_VIRTUAL_ANALOG, // SynthMode::VIRTUAL_ANALOG
	    l10n::String::STRING_FOR_PHYSICAL,       // SynthMode::PHYSICAL
	};
	static_assert(kOptionNames.size() == kNumSynthModes);
	// The physical mode's option is last, so leaving it out leaves the others' indices as they are
	static_assert(util::to_underlying(::SynthMode::PHYSICAL) == kNumSynthModes - 1);

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		deluge::vector<std::string_view> options;
		for (l10n::String name : kOptionNames) {
			options.push_back(l10n::getView(name));
		}
		if (!physicalSelectable()) {
			options.pop_back();
		}
		return options;
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		return (sound->sources[0].oscType <= kLastRingmoddableOscType
		        && sound->sources[1].oscType <= kLastRingmoddableOscType);
	}

private:
	/// The physical mode can be chosen once it's turned on in the community features. A sound already in it (loaded
	/// from a file) shows it either way, and can be switched out of it
	[[nodiscard]] static bool physicalSelectable() {
		return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::EnablePhysicalEngine)
		       || (soundEditor.currentSound != nullptr && soundEditor.currentSound->synthMode == ::SynthMode::PHYSICAL);
	}

	// Whether the last switch into the physical mode left out the cables, showing why
	bool cables_refused_ = false;
};
} // namespace deluge::gui::menu_item
