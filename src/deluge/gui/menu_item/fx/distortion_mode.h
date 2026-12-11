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
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "util/misc.h"

namespace deluge::gui::menu_item::fx {

/// Which saturation, bitcrush and decimation: the legacy ones, which files that use them load with, or the smooth
/// ones (ModControllableAudio::distortionMode)
class DistortionModeSelection final : public Selection {
public:
	using Selection::Selection;

	void readCurrentValue() override {
		this->setValue(util::to_underlying(soundEditor.currentModControllable->distortionMode));
	}
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		auto mode = static_cast<DistortionMode>(this->getValue());

		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			Kit* kit = getCurrentKit();
			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					static_cast<SoundDrum*>(thisDrum)->distortionMode = mode;
				}
			}
		}
		// Or, the normal case of just one sound
		else {
			soundEditor.currentModControllable->distortionMode = mode;
		}
	}
	deluge::vector<std::string_view> getOptions([[maybe_unused]] OptType optType) override {
		using enum l10n::String;
		return {l10n::getView(STRING_FOR_LEGACY), l10n::getView(STRING_FOR_SMOOTH)};
	}
};

} // namespace deluge::gui::menu_item::fx
