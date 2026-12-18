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

#include "storage/load/preset_follow_ups.h"

#include "board_config.h"
#include "storage/preset_acquisition.h"

import std;

namespace deluge::storage::load {
namespace {

PLACE_SDRAM_BSS std::array<PresetFollowUp, kPresetConsumerCount> g_follow_ups;

} // namespace

void set_follow_up(deluge::storage::PresetConsumer consumer, PresetFollowUp follow_up) {
	g_follow_ups[static_cast<size_t>(consumer)] = follow_up;
}

bool run_follow_up(const deluge::storage::PresetRequest& request, const deluge::storage::AcquireResult& acquired) {
	const PresetFollowUp follow_up = g_follow_ups[static_cast<size_t>(request.consumer)];
	if (follow_up == nullptr) {
		return false;
	}
	follow_up(request, acquired);
	return true;
}

} // namespace deluge::storage::load
