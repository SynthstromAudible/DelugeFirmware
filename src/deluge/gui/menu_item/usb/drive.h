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

#include "drivers/usb/usb_drive.h"
#include "gui/menu_item/menu_item.h"
#include "gui/ui/sound_editor.h"

namespace deluge::gui::menu_item::usb {

/// Shares the SD card with a computer as a USB drive, for as long as it's wanted (usb_drive::run())
class Drive final : public MenuItem {
public:
	using MenuItem::MenuItem;

	MenuItem* selectButtonPress() override {
		usb_drive::run();
		soundEditor.displayOrLanguageChanged(); // Puts the menu back on the display
		return NO_NAVIGATION;
	}

	bool shouldEnterSubmenu() override { return false; }
};

} // namespace deluge::gui::menu_item::usb
