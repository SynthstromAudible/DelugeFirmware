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
#include "dsp/stereo_width.h"
#include "gui/menu_item/integer.h"
#include "gui/ui/sound_editor.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"

namespace deluge::gui::menu_item {

/// The stereo width of whatever's being edited: a sound, a kit, an audio clip or the song. Negative narrows towards
/// mono, zero leaves the signal alone, positive widens.
class StereoWidth final : public Integer {
public:
	using Integer::Integer;
	void readCurrentValue() override { this->setValue(soundEditor.currentModControllable->stereoWidth); }
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		const int32_t current_value = this->getValue();

		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			Kit* kit = getCurrentKit();

			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					static_cast<SoundDrum*>(thisDrum)->stereoWidth = current_value;
				}
			}
		}
		// Or, the normal case of just one sound, kit, audio clip or song
		else {
			soundEditor.currentModControllable->stereoWidth = current_value;
		}
	}
	[[nodiscard]] int32_t getMaxValue() const override { return dsp::kMaxStereoWidth; }
	[[nodiscard]] int32_t getMinValue() const override { return -dsp::kMaxStereoWidth; }
	// Zero in the middle, like the pan beside it
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return PAN; }
};

} // namespace deluge::gui::menu_item
