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

#include "gui/context_menu/select_synth_type.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "model/settings/runtime_feature_settings.h"
#include "processing/sound/sound_template.h"
#include <array>

namespace deluge::gui::context_menu {
SelectSynthType selectSynthType{};

namespace {
constexpr std::array<SynthType, 5> kTypes{{
    {.mode = SynthMode::SUBTRACTIVE},
    {.mode = SynthMode::SUBTRACTIVE, .is_dx = true},
    {.mode = SynthMode::FM},
    {.mode = SynthMode::VIRTUAL_ANALOG},
    {.mode = SynthMode::PHYSICAL},
}};
} // namespace

char const* SelectSynthType::getTitle() {
	return l10n::get(l10n::String::STRING_FOR_SYNTH_MODE);
}

std::span<char const*> SelectSynthType::getOptions() {
	using enum l10n::String;
	static std::array<char const*, kTypes.size()> names;
	names = {l10n::get(STRING_FOR_SUBTRACTIVE), l10n::get(STRING_FOR_DX7), l10n::get(STRING_FOR_FM),
	         l10n::get(STRING_FOR_VIRTUAL_ANALOG), l10n::get(STRING_FOR_PHYSICAL)};
	return names;
}

bool SelectSynthType::isCurrentOptionAvailable() {
	const SynthType type = kTypes[currentOption];
	if (type.is_dx) {
		return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::EnableDX7Engine);
	}
	return type.mode != SynthMode::PHYSICAL
	       || runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::EnablePhysicalEngine);
}

bool SelectSynthType::acceptCurrentOption() {
	// Close first: a DX7 synth opens its menu
	display->setNextTransitionDirection(-1);
	close();

	const SynthType type = kTypes[currentOption];
	if (kit_row_y != kNoSelection) {
		instrumentClipView.createSynthForKitRow(kit_row_y, type);
	}
	else if (instrumentClipView.createNewInstrument(OutputType::SYNTH, type) && getRootUI() == &keyboardScreen) {
		keyboardScreen.selectLayout(0);
	}
	return true; // Already closed
}
} // namespace deluge::gui::context_menu
