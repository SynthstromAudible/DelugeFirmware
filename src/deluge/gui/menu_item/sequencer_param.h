/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "gui/menu_item/unpatched_param.h"

namespace deluge::gui::menu_item {

/// A menu item for a parameter of the sequencer collection (an arpeggiator's), edited as an unpatched one is
class SequencerParam : public UnpatchedParam {
public:
	using UnpatchedParam::UnpatchedParam;

protected:
	[[nodiscard]] bool isSequencerParam() const final { return true; }
};

} // namespace deluge::gui::menu_item
