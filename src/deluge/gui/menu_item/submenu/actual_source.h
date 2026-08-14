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
#include "gui/ui/sound_editor.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"
#include "string.h"

namespace deluge::gui::menu_item::submenu {
class ActualSource final : public HorizontalMenu {
public:
	ActualSource(l10n::String newName, std::span<MenuItem*> newItems, uint8_t sourceId)
	    : HorizontalMenu(newName, newItems), source_id_{sourceId} {}

	[[nodiscard]] std::string_view getName() const override { return getNameOrTitle(title); }
	[[nodiscard]] std::string_view getTitle() const override {
		// Deliberately says nothing about the keyboard zone. Once any zone has variants, everything
		// left on this page - type, reverse, repeat, speed, pitch/speed, interpolation - is a setting
		// for the whole oscillator; the zone-scoped items have moved under VARIANTS. Naming a zone
		// here would claim a scope the page doesn't have. The zone is named on the Variants screen and
		// its slot pages instead, which is where editing really is confined to one zone.
		auto l10nString = title;

		// If we are in the sample oscillator menu and not on the first page,
		// we display OSC1/2 SAMPLE as the menu title
		const auto& source = soundEditor.currentSound->sources[source_id_];
		if (renderingStyle() == HORIZONTAL && source.oscType == OscType::SAMPLE && paging.visiblePageNumber > 0) {
			l10nString = l10n::String::STRING_FOR_OSC_SAMPLE_MENU_TITLE;
		}

		return getNameOrTitle(l10nString);
	}

	// 7seg Only
	void drawName() override {
		if (synth_mode::hasModulators(soundEditor.currentSound->synthMode)) {
			char buffer[5];
			strcpy(buffer, "CAR");
			intToString(source_id_ + 1, buffer + 3);
			display->setText(buffer);
		}
		else {
			Submenu::drawName();
		}
	}

private:
	uint8_t source_id_;
	mutable std::string name_or_title_;

	std::string_view getNameOrTitle(l10n::String l10n) const {
		std::string result = l10n::get(l10n);
		asterixToInt(result.data(), source_id_ + 1);
		name_or_title_ = result;
		return name_or_title_;
	}
};

} // namespace deluge::gui::menu_item::submenu
