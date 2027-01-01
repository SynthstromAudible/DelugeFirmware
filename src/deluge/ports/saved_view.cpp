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

#include "ports/saved_view.h"

#include "app/ui_host.h"
#include "ports/view.h"

#include "board_config.h"
#include "storage/save/view_record.h"
#include "ui/scenes/save/save_scene.h"

import std.compat;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.shell.surfaces;

namespace deluge::gui::ui {

namespace {

using Preview = decltype(storage::save::SavedView::preview);

/// The pads as the save browser opened over them, and whether that has happened.
PLACE_SDRAM_BSS Preview g_kept;
PLACE_SDRAM_BSS bool g_kept_valid;

/// @brief The pads as the shell last drew them, each row of the song's picture as wide as the board's grid allows.
Preview pads_now() {
	Preview out{};
	deluge::ui::shell::GridSurface& surface = deluge::app::ui_host().surfaces().grid();
	if (!surface.grid_storage.has_value()) {
		return out;
	}
	const deluge::ui::gfx::grid::PadGrid& grid = surface.grid();
	const size_t rows = std::min<size_t>(out.size(), grid.dims().rows);
	const size_t cols = std::min<size_t>(out[0].size(), grid.dims().cols());
	for (size_t y = 0; y < rows; y++) {
		for (size_t x = 0; x < cols; x++) {
			out[y][x] = grid.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
		}
	}
	return out;
}

/// @brief The view the user is in as a save asks for it: the arranger as the root, a clip view as the root, and the
///        picture `SaveSongUI` kept of the pads as the save browser opened.
///
/// The root is the view under whatever lies over it (a menu, the save browser), so it is the same for a save made from
/// the browser as for one made with nothing over the view. The picture is the one kept as the save browser opened,
/// while it is up, and otherwise the pads as they stand.
storage::save::SavedView saved_view_now() {
	storage::save::SavedView view;
	view.in_arrangement_view = deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kArranger);
	// None with no root view up: the save then names the view the song was loaded in.
	if (deluge::ports::view::root_kind()) {
		view.clip_view_root = deluge::ports::view::root().clip_minder;
	}
	const bool browsing = g_kept_valid && deluge::ui::scenes::save::save_scene().is_open();
	view.preview = browsing ? g_kept : pads_now();
	return view;
}

} // namespace

void installSavedView() {
	storage::save::set_saved_view_source(&saved_view_now);
}

void keepSavedPreview() {
	g_kept = pads_now();
	g_kept_valid = true;
}

} // namespace deluge::gui::ui
