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

#include "gui/ui/saved_view.h"
#include "ports/view.h"

#include "board_layout.hpp"
#include "hid/led/pad_leds.h"
#include "storage/save/view_record.h"

import std.compat;

namespace deluge::gui::ui {

namespace {

/// @brief The view the user is in as a save asks for it: the arranger as the root, a clip view as the root, and the
///        picture `SaveSongUI` kept of the pads as the save browser opened.
///
/// The root is the view under whatever lies over it (a menu, the save browser), so it is the same for a save made from
/// the browser as for one made with nothing over the view. The picture is read now, not kept: the pads' image store
/// holds it from the browser's opening to the save.
storage::save::SavedView saved_view_now() {
	storage::save::SavedView view;
	view.in_arrangement_view = deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kArranger);
	// None with no root view up: the save then names the view the song was loaded in.
	if (deluge::ports::view::root_kind()) {
		view.clip_view_root = deluge::ports::view::root().clip_minder;
	}
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; x++) {
			view.preview[y][x] = PadLEDs::imageStore[y][x];
		}
	}
	return view;
}

} // namespace

void installSavedView() {
	storage::save::set_saved_view_source(&saved_view_now);
}

} // namespace deluge::gui::ui
