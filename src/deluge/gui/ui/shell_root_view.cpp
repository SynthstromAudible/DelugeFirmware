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

/// @file
/// @brief The root view's one instance, and each root's constant answers about itself.

#include "gui/ui/shell_root_view.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "definitions_cxx.hpp"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/scene.h"

namespace deluge::gui::ui {

RootViewTraits root_view_traits(deluge::ui::shell::SceneKind kind) {
	namespace kinds = deluge::ui::scenes::root_kind;
	if (kind == kinds::kSession) {
		return {.type = UIType::SESSION};
	}
	if (kind == kinds::kArranger) {
		return {.type = UIType::ARRANGER, .triplets = false};
	}
	if (kind == kinds::kKeyboard) {
		return {.type = UIType::KEYBOARD_SCREEN};
	}
	if (kind == kinds::kPerformance) {
		return {.type = UIType::PERFORMANCE};
	}
	if (kind == kinds::kAudioClip) {
		return {.type = UIType::AUDIO_CLIP, .triplets = false};
	}
	if (kind == kinds::kInstrumentClip) {
		return {.type = UIType::INSTRUMENT_CLIP, .blank_while_leaving = true};
	}
	if (kind == kinds::kAutomation) {
		return {.type = UIType::AUTOMATION, .blank_while_leaving = true};
	}
	return {.type = UIType::NONE};
}

PLACE_SDRAM_BSS ShellRootView shellRootView;

} // namespace deluge::gui::ui
