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
#include "gui/menu_item/horizontal_menu.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::submenu {
/// The UNISON page, gone where none of its items apply (the physical mode has no unison yet) rather than opening blank
class Unison final : public HorizontalMenu {
public:
	using HorizontalMenu::HorizontalMenu;

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		return !synth_mode::usesPhysicalModels(static_cast<Sound*>(modControllable)->synthMode);
	}
	// Not even a "-" in the VOICE page's column for it
	[[nodiscard]] bool hideWhenIrrelevant() const override { return true; }
};
} // namespace deluge::gui::menu_item::submenu
