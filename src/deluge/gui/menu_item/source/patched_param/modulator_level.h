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
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/paired_sound.h"
#include "gui/menu_item/source/patched_param.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::source::patched_param {
/// In SynthMode::VIRTUAL_ANALOG this is the warper's colour; a virtual analog FM warper's is its depth. In
/// SynthMode::PHYSICAL it's the resonator's level
class ModulatorLevel final : public PatchedParam, public FormattedTitle {
public:
	ModulatorLevel(l10n::String name, int32_t newP, uint8_t source_id)
	    : PatchedParam(name, newP, source_id), FormattedTitle(name, source_id + 1),
	      paired_title_(l10n::String::STRING_FOR_MOD_COLOUR_MENU_TITLE, source_id + 1),
	      physical_title_(l10n::String::STRING_FOR_MOD_LEVEL_MENU_TITLE, source_id + 1) {}

	[[nodiscard]] std::string_view getTitle() const override {
		if (editingPhysicalSound()) {
			return physical_title_.title();
		}
		return editingPairedSound() ? paired_title_.title() : FormattedTitle::title();
	}
	[[nodiscard]] std::string_view getName() const override { return getTitle(); }

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		// In the warper modes, only while the modulator's warp reads it
		return modulatorControlApplies(sound->synthMode, sound->analogWarpTypes[source_id_], WarperControl::LEVEL);
	}

	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return BAR; }

	void getColumnLabel(StringBuf& label) override {
		// "FM Mod1 level" without its "FM"; the paired-source name has none
		label.append(editingPairedSound() ? getName().data() : getName().substr(2).data());
	}

private:
	FormattedTitle paired_title_;
	FormattedTitle physical_title_;
};

} // namespace deluge::gui::menu_item::source::patched_param
