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
#include "gui/ui/shell_root_view.h"
#include "ui/scenes/root_kinds.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp" // kDisplayWidth, the same include sound_editor.cpp itself uses
#include "gui/ui/legacy_ui_modes.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "model/clip/clip.h"
#include "model/song/song.h" // currentSong, getCurrentClip()
#include "ports/view.h"
#include "processing/engines/audio_engine.h"

#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/registry.h"
#include "ui/shell/gesture.h"

import std.compat;

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace deluge::gui::ui {

bool menuShowsAutomationViewParam() {
	return deluge::ui::scenes::menu_scene().shows_automation_param();
}

bool rootKeepsShortcutPad(int32_t x, int32_t y) {
	return deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation) && x == 0 && (y == 6 || y == 7);
}

void forwardClipAuditionPad(int32_t x, int32_t y, int32_t velocity) {
	const Clip* clip = getCurrentClip();
	if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
		(void)shellRootView.padActionOf(deluge::ui::scenes::root_kind::kInstrumentClip, x, y, velocity);
	}
}

bool rootTakesAuditionPad() {
	return deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip);
}

ShortcutPadGate shortcutPadGate(bool shift) {
	// `potentialShortcutPadAction`'s `ignoreAction`: with SHIFT up, only an audition over the instrument clip view.
	if (!shift
	    && !(deluge::ports::view::held(deluge::ui::shell::Gesture::Auditioning)
	         && deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kInstrumentClip))) {
		return ShortcutPadGate::Forward;
	}
	// Neither a record count-in nor a stem export lets the press through.
	if (!deluge::ports::view::held_within(
	        {deluge::ui::shell::Gesture::Auditioning, deluge::ui::shell::Gesture::AffectEntireHeld})
	    || deluge::gui::ui::engine_mode_active()) {
		return ShortcutPadGate::Swallow;
	}
	return shift ? ShortcutPadGate::Shift : ShortcutPadGate::Audition;
}

bool renderClipViewSidebarUnderMarker(uint32_t whichRows, Color image[][kDisplayWidth + kSideBarWidth],
                                      uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) {
	if (!deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kKeyboard)) {
		return false;
	}
	return instrumentClipRenderSidebar(whichRows, image, occupancyMask);
}

} // namespace deluge::gui::ui
