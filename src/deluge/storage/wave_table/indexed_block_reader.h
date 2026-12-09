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
/// @brief A BlockReader over a file of its own that reads the block its index names, wherever the last read left off.

#include "base/error.h"
#include "io/file.hpp"
#include "storage/audio/file_byte_source.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::storage {

/// @brief Fills its buffer with block @p clusterIndex of @p file (offset clusterIndex × the buffer's size): a
/// FileByteSource over it may skip clusters (seekForwardTo past several), which the deserializer's sequential reader
/// cannot.
class IndexedBlockReader final : public BlockReader {
public:
	/// @param file   The file, open for reading; it outlives the reader.
	/// @param buffer The block buffer, Cluster::size bytes in the firmware; it outlives the reader.
	IndexedBlockReader(io::File& file, std::span<std::byte> buffer) : file_{file}, buffer_{buffer} {}

	[[nodiscard]] std::span<std::byte> blockBuffer() override { return buffer_; }
	[[nodiscard]] Error readBlock(uint32_t clusterIndex) override;

private:
	io::File& file_;
	std::span<std::byte> buffer_;
};

} // namespace deluge::storage
