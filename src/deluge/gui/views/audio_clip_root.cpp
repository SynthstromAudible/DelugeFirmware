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
/// @brief The audio clip view's one instance, and the half of its focus the scene cannot take.

#include "gui/views/audio_clip_root.h"
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_root_view.h"
#include "gui/views/instrument_clip_root.h"
#include "ports/knob_focus.h"
#include "ports/view.h"
#include "ui/scenes/root_kinds.h"

#include "gui/views/automation_root.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
import std.compat;

void undoClipScroll(int32_t scroll) {
	if (deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kAudioClip)) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		deluge::gui::ui::shellRootView.navigationRestored();
	}
	else if (deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kAutomation)) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		automation_navigation_restored();
	}
	else if (deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kInstrumentClip)) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		instrumentClipNavigationRestored();
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::ClipNavigation);
}

void undoClipZoom(int32_t zoomMagnitude, int32_t scroll, uint32_t zoomBefore) {
	if (deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kAudioClip)) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		deluge::gui::ui::shellRootView.navigationRestored();
	}
	else if (deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kAutomation)) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		automation_navigation_restored();
	}
	else if (deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kInstrumentClip)) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		instrumentClipNavigationRestored();
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::ClipNavigation);
}
