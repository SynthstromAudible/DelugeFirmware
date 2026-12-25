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
/// @brief What a pad the menu claims no part of asks of the legacy root views. See `shell_pad_forward.h`.

#include "gui/ui/shell_pad_forward.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp" // kDisplayWidth, the same include sound_editor.cpp itself uses
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/ui.h" // getRootUI(), currentUIMode, UI_MODE_NONE
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "model/clip/clip.h"
#include "model/song/song.h" // currentSong, getCurrentClip()
#include "processing/engines/audio_engine.h"

#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/registry.h"

import std.compat;

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace deluge::gui::ui {

bool menuShowsAutomationViewParam() {
	return deluge::ui::scenes::menu_scene().shows_automation_param();
}

bool rootKeepsShortcutPad(int32_t x, int32_t y) {
	return automation_is(getRootUI()) && x == 0 && (y == 6 || y == 7);
}

void forwardClipAuditionPad(int32_t x, int32_t y, int32_t velocity) {
	const Clip* clip = getCurrentClip();
	if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
		(void)instrumentClipRootView().padAction(x, y, velocity);
	}
}

bool rootTakesAuditionPad() {
	return instrumentClipIs(getRootUI());
}

ShortcutPadGate shortcutPadGate(bool shift) {
	// `potentialShortcutPadAction`'s `ignoreAction`: with SHIFT up, only an audition over the instrument clip view.
	if (!shift && !(isUIModeActive(UI_MODE_AUDITIONING) && instrumentClipIs(getRootUI()))) {
		return ShortcutPadGate::Forward;
	}
	static constexpr uint32_t kShortcutPadUIModes[] = {UI_MODE_AUDITIONING,
	                                                   UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR, 0};
	// The list names neither a record count-in's mode nor a stem export's.
	if (!isUIModeWithinRange(kShortcutPadUIModes) || deluge::gui::ui::engine_mode_active()) {
		return ShortcutPadGate::Swallow;
	}
	return shift ? ShortcutPadGate::Shift : ShortcutPadGate::Audition;
}

bool renderClipViewSidebarUnderMarker(uint32_t whichRows, Color image[][kDisplayWidth + kSideBarWidth],
                                      uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (getRootUI() != &keyboardScreen) {
		return false;
	}
	return instrumentClipRenderSidebar(whichRows, image, occupancyMask);
}

} // namespace deluge::gui::ui
