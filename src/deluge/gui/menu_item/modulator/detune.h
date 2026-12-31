/*
 * Copyright © 2026 Mark Adams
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
#include "gui/menu_item/integer.h"
#include "gui/ui/sound_editor.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "model/voice/paired_source_controls.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::modulator {

/// How far a modulator is off its ratio in SynthMode::VIRTUAL_ANALOG and PHYSICAL, in cents (Sound::analogWarpDetunes)
class Detune final : public Integer, public FormattedTitle {
public:
	Detune(l10n::String name, l10n::String title_format_str, uint8_t source_id)
	    : Integer(name), FormattedTitle(title_format_str, source_id + 1), source_id_(source_id) {}

	[[nodiscard]] std::string_view getTitle() const override { return FormattedTitle::title(); }

	[[nodiscard]] int32_t getMinValue() const override { return -kMaxWarpDetune; }
	[[nodiscard]] int32_t getMaxValue() const override { return kMaxWarpDetune; }
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return NUMBER; }

	void readCurrentValue() override { this->setValue(soundEditor.currentSound->analogWarpDetunes[source_id_]); }
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		const auto cents = static_cast<int8_t>(this->getValue());
		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			for (Drum* drum = getCurrentKit()->firstDrum; drum != nullptr; drum = drum->next) {
				if (drum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(drum);
					if (synth_mode::hasPairedSources(soundDrum->synthMode)) {
						soundDrum->analogWarpDetunes[source_id_] = cents;
					}
				}
			}
		}
		else {
			soundEditor.currentSound->analogWarpDetunes[source_id_] = cents;
		}
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		return synth_mode::hasPairedSources(sound->synthMode)
		       && modulatorControlApplies(sound->synthMode, sound->analogWarpTypes[source_id_], WarperControl::RATIO);
	}
	// Not a "-" in the modes without it
	[[nodiscard]] bool hideWhenIrrelevant() const override { return true; }

private:
	uint8_t source_id_;
};

} // namespace deluge::gui::menu_item::modulator
