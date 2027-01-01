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

#include "gui/context_menu/context_menu.h"

namespace deluge::gui::context_menu {

/// Popup list of the types a new synth can be. SELECT creates the highlighted one, BACK cancels.
class SelectSynthType final : public ContextMenu {
public:
	SelectSynthType() = default;
	bool canSeeViewUnderneath() override { return true; }
	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	/// The DX7 and physical engines are only offered once turned on in the community features
	bool isCurrentOptionAvailable() override;
	bool acceptCurrentOption() override;

	/// The kit row on screen the synth goes in, or kNoSelection to replace the clip's instrument. Set before openUI()
	int32_t kit_row_y = kNoSelection;
};

extern SelectSynthType selectSynthType;
} // namespace deluge::gui::context_menu
