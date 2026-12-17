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
#include "model/channel/working_copy_table.h"

#include "processing/engines/audio_engine.h"
#include <cstddef>

namespace deluge::channel {

bool reserve_retirements(std::size_t count) noexcept {
	try {
		AudioEngine::reserveRetirements(count);
		return true;
	} catch (...) {
		return false;
	}
}

void retire(RetiredCopy copy) {
	AudioEngine::retireMemory(copy.memory, copy.destroy);
}

} // namespace deluge::channel
