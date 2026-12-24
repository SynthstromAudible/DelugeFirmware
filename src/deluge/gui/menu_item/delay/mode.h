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
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "model/clip/clip.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"

namespace deluge::gui::menu_item::delay {

/// Macro: the amount is the feedback too. Feedback: that has its own control
class Mode final : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override {
		this->setValue(soundEditor.currentModControllable->delay.mode == DelayMode::FEEDBACK ? 1 : 0);
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		DelayMode mode = this->getValue() != 0 ? DelayMode::FEEDBACK : DelayMode::MACRO;
		ModControllableAudio* modControllable = soundEditor.currentModControllable;

		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

			Kit* kit = getCurrentKit();

			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					static_cast<SoundDrum*>(thisDrum)->setDelayMode(currentSong, kit, mode);
				}
			}
		}
		// Or, the normal case of just one sound
		else {
			bool isSong = modControllable == &currentSong->globalEffectable;
			modControllable->setDelayMode(currentSong, isSong ? nullptr : getCurrentClip()->output, mode);
		}
	}
	deluge::vector<std::string_view> getOptions(OptType optType) override {
		using enum l10n::String;
		return {l10n::getView(STRING_FOR_DELAY_MODE_MACRO),
		        l10n::getView(optType == OptType::SHORT ? STRING_FOR_FEEDBACK_SHORT : STRING_FOR_DELAY_MODE_FEEDBACK)};
	}
};

} // namespace deluge::gui::menu_item::delay
