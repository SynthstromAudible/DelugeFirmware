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

#include "storage/wave_table/indexed_block_reader.h"
#include "base/error.h"
#include <cstdint>

namespace deluge::storage {

Error IndexedBlockReader::readBlock(uint32_t clusterIndex) {
	if (!file_.seek(static_cast<uint32_t>(clusterIndex * buffer_.size()))) {
		return Error::SD_CARD;
	}
	return file_.read(buffer_) ? Error::NONE : Error::SD_CARD;
}

} // namespace deluge::storage
