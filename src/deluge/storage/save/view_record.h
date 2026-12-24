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

/// @file
/// @brief What a song file records of the user's view, and the port the UI fills it through.
///
/// The song file carries three facts of the view the user was in when it was saved: whether the arranger was the root,
/// whether the current clip was open in a clip view, and the picture of the song view the load browser shows beside
/// the name. They are the UI's to know, so the save asks for them through a source the UI installs. With no source
/// installed (a tool that saves with no UI) the file records no arrangement view, a blank picture, and no clip view
/// of its own: the current clip is then saved in the view its song was loaded in.

#include "board_layout.hpp"

import std.compat;

import deluge.ui.gfx.color;

namespace deluge::storage::save {

/// @brief The view a song is saved in.
struct SavedView {
	/// The arranger is the root view.
	bool in_arrangement_view = false;
	/// Whether the root is a clip view (the current clip is saved as the one being edited), or not (as the one
	/// selected). Empty where there is no root view, which saves the view the song was loaded in.
	std::optional<bool> clip_view_root;
	/// The song view's picture: `kDisplayHeight` rows of pads with the sidebar, each pad's colour at full brightness.
	std::array<std::array<deluge::ui::gfx::Color, kDisplayWidth + kSideBarWidth>, kDisplayHeight> preview{};
};

/// @brief Installs @p source, which a save calls for the view it records; null removes it.
void set_saved_view_source(SavedView (*source)());

/// @return What the installed source reports now, or a view with nothing in it where there is none.
[[nodiscard]] SavedView saved_view();

} // namespace deluge::storage::save
