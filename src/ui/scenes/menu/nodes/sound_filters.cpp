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
/// @brief The filters subtree's exported root span. The `Node` literals themselves are in `sound_filters.h` -- see
///        the note there on why they are header-visible.

#include "ui/scenes/menu/nodes/sound_filters.h"
#include "ui/scenes/menu/node.h"
#include <span>

namespace deluge::ui::scenes::menu::nodes {

namespace {
constexpr const Node* kRoots[] = {&sound_filters};
} // namespace

const std::span<const Node* const> kSoundFiltersChildren{kRoots};

} // namespace deluge::ui::scenes::menu::nodes
