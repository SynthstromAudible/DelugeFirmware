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
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/toggle.h"
#include "gui/ui/sound_editor.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::osc {

/// SynthMode::SID: whether an oscillator is ring modulated by the other (Sound::sidRing). Offered only for the waves
/// that hear it, the ones read from the triangle
class Ring final : public Toggle, public FormattedTitle {
public:
	Ring(l10n::String name, l10n::String title_format_str, uint8_t source_id)
	    : Toggle(name), FormattedTitle(title_format_str, source_id + 1), source_id_{source_id} {}

	[[nodiscard]] std::string_view getTitle() const override { return FormattedTitle::title(); }

	void readCurrentValue() override { this->setValue(soundEditor.currentSound->sidRing[source_id_]); }
	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		const bool ring = this->getValue();
		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			for (Drum* drum = getCurrentKit()->firstDrum; drum != nullptr; drum = drum->next) {
				if (drum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(drum);
					if (synth_mode::usesSidOscillators(soundDrum->synthMode)) {
						soundDrum->sidRing[source_id_] = ring;
					}
				}
			}
		}
		else {
			soundEditor.currentSound->sidRing[source_id_] = ring;
		}
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		const auto* sound = static_cast<Sound*>(modControllable);
		return synth_mode::usesSidOscillators(sound->synthMode)
		       && deluge::dsp::fixed::sid::rings(sound->sidWaves[source_id_]);
	}

	void getColumnLabel(StringBuf& label) override { label.append(l10n::get(l10n::String::STRING_FOR_RING_MOD)); }

private:
	uint8_t source_id_;
};

} // namespace deluge::gui::menu_item::osc
