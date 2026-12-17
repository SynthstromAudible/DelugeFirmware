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
/// @brief Reading and writing a FloatTable's record on the card (float_table_cache.h's format).

#include "base/error.h"
#include "storage/wave_table/float_table.h"
#include "storage/wave_table/float_table_cache.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace deluge::storage {

/// @brief Adopts @p source_path's record of @p want's kind into @p table when it is @p want's: the header checked,
/// the samples read straight into the table's own block. On a miss @p table gets no new table: a miss before the
/// samples are read leaves it as it was, and one while reading them leaves it empty.
[[nodiscard]] std::expected<void, CacheMiss> load_cached(std::string_view source_path, const CacheKey& want,
                                                         FloatTable& table);

/// @brief The SourceHash of the @p length bytes at @p start of the file at @p path, read through @p buffer a piece at
/// a time (larger pieces read faster: on the A9, 1 MiB in 166 ms at 32 KiB, 135 ms at 128 KiB).
/// @return The hash, or FILE_UNREADABLE when the file cannot be opened or ends before the range does.
[[nodiscard]] std::expected<uint64_t, Error> hash_file_range(std::string_view path, uint32_t start, uint32_t length,
                                                             std::span<std::byte> buffer);

/// @brief Writes @p table's record for @p source_path under @p key: kCacheDir made when absent, the record written to
/// its .TMP name, the old record removed, and the .TMP renamed over it, so a failure leaves the old record or none,
/// never a torn one.
/// @return NONE, or WRITE_FAIL with no .TMP left behind.
[[nodiscard]] Error store_cached(std::string_view source_path, const CacheKey& key, const FloatTable& table);

} // namespace deluge::storage
