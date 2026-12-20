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
#include "gui/l10n/l10n.h"
#include "gui/menu_item/paired_sound.h"
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "model/voice/paired_source_controls.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::modulator {
/// In SynthMode::FM modulator 2's destination: the carriers or modulator 1. In SynthMode::PHYSICAL the routing of the
/// exciters into the resonators
class Destination final : public Selection {
public:
	Destination(l10n::String name, l10n::String title_str) : Selection(name, title_str) {}

	[[nodiscard]] std::string_view getName() const override {
		return editingPhysicalSound() ? l10n::getView(l10n::String::STRING_FOR_ROUTING) : Selection::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		return editingPhysicalSound() ? l10n::getView(l10n::String::STRING_FOR_ROUTING) : Selection::getTitle();
	}
	void readCurrentValue() override {
		Sound* sound = soundEditor.currentSound;
		this->setValue(editingPhysicalSound() ? static_cast<int32_t>(sound->physicalRouting)
		                                      : sound->modulator1ToModulator0);
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		int32_t current_value = this->getValue();
		const bool physical = editingPhysicalSound();

		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

			Kit* kit = getCurrentKit();

			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(thisDrum);

					// Note: we need to apply the same filtering as stated in the isRelevant() function, and the
					// routing is another setting in the physical mode
					if (physical) {
						if (synth_mode::usesPhysicalModels(soundDrum->synthMode)) {
							soundDrum->physicalRouting = static_cast<PhysicalRouting>(current_value);
						}
					}
					else if (synth_mode::allowsModulatorRouting(soundDrum->synthMode)
					         && !synth_mode::usesPhysicalModels(soundDrum->synthMode)) {
						soundDrum->modulator1ToModulator0 = current_value;
					}
				}
			}
		}
		// Or, the normal case of just one sound
		else if (physical) {
			soundEditor.currentSound->physicalRouting = static_cast<PhysicalRouting>(current_value);
		}
		else {
			soundEditor.currentSound->modulator1ToModulator0 = current_value;
		}
	}
	deluge::vector<std::string_view> getOptions(OptType optType) override {
		using enum l10n::String;
		if (editingPhysicalSound()) {
			return {
			    l10n::getView(STRING_FOR_PAIRS),
			    l10n::getView(STRING_FOR_CHAIN),
			    l10n::getView(STRING_FOR_PARALLEL),
			};
		}
		return {
		    l10n::getView(STRING_FOR_CARRIERS),
		    optType == OptType::SHORT ? l10n::getView(l10n::built_in::seven_segment, STRING_FOR_MODULATOR_1)
		                              : l10n::getView(STRING_FOR_MODULATOR_1),
		};
	}
	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		return synth_mode::allowsModulatorRouting(sound->synthMode);
	}
};

} // namespace deluge::gui::menu_item::modulator
