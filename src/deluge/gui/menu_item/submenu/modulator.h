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
#include "gui/menu_item/paired_sound.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::submenu {
class Modulator final : public HorizontalMenu {
public:
	using HorizontalMenu::HorizontalMenu;

	// In SynthMode::VIRTUAL_ANALOG and PHYSICAL a modulator isn't only FM: it has a warp type. So it's just
	// "Modulator 1"
	[[nodiscard]] std::string_view getName() const override {
		return editingPairedSound() ? l10n::getView(pairedName()) : HorizontalMenu::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		return editingPairedSound() ? l10n::getView(pairedName()) : HorizontalMenu::getTitle();
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		// KEOS's engine ignores the modulators (renderKeos drops the voice's modulator state), so the pages are
		// hidden in this mode even though the trait still reports modulators. Menu-scoped: params, rendering and
		// save/load are untouched
		return synth_mode::hasModulators(sound->synthMode) && sound->synthMode != SynthMode::KEOS;
	}

private:
	[[nodiscard]] l10n::String pairedName() const {
		return name == l10n::String::STRING_FOR_FM_MODULATOR_2 ? l10n::String::STRING_FOR_MODULATOR_2
		                                                       : l10n::String::STRING_FOR_MODULATOR_1;
	}
};

} // namespace deluge::gui::menu_item::submenu
